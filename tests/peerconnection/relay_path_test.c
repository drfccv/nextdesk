/* Run against the libnice built with the MiniRTC patches and a local Coturn. */
#include <agent.h>
#include <punch.h>
#include <gio/gio.h>
#include <glib.h>
#include <string.h>
#if defined(__linux__)
#include <linux/filter.h>
#include <sys/socket.h>
#endif

typedef struct {
  NiceAgent *agent;
  guint stream;
  gboolean gathered;
  gboolean ready;
  gboolean expect_relay;
  gboolean relay_seen;
  gboolean direct_seen;
  gboolean recovered;
  NiceAddress relay_local;
  NiceAddress relay_remote;
  guint received_recovered;
  guint received_relay;
  guint received_direct;
  guint ready_count;
} Peer;

static void gathering_done (NiceAgent *agent, guint stream, gpointer data) {
  Peer *peer = data;
  peer->gathered = TRUE;
}

static void state_changed (NiceAgent *agent, guint stream, guint component,
                           guint state, gpointer data) {
  Peer *peer = data;
  g_assert_cmpuint (state, !=, NICE_COMPONENT_STATE_FAILED);
  peer->ready = state == NICE_COMPONENT_STATE_READY;
  if (peer->ready)
    peer->ready_count++;
}

static void selected_pair (NiceAgent *agent, guint stream, guint component,
                           NiceCandidate *local, NiceCandidate *remote,
                           gpointer data) {
  Peer *peer = data;
  gboolean relay = local->type == NICE_CANDIDATE_TYPE_RELAYED ||
                   remote->type == NICE_CANDIDATE_TYPE_RELAYED;
  if (relay) {
    g_assert_true (peer->expect_relay);
    if (peer->direct_seen) {
      g_assert_true (nice_address_equal (&local->addr, &peer->relay_local));
      g_assert_true (nice_address_equal (&remote->addr, &peer->relay_remote));
      peer->recovered = TRUE;
    }
    peer->relay_local = local->addr;
    peer->relay_remote = remote->addr;
    peer->relay_seen = TRUE;
  } else {
    if (peer->expect_relay) {
      g_assert_true (peer->relay_seen);
      g_assert_cmpuint (peer->received_relay, >, 0);
    }
    peer->direct_seen = TRUE;
  }
}

static void receive (NiceAgent *agent, guint stream, guint component,
                     guint len, gchar *buffer, gpointer data) {
  Peer *peer = data;
  if (len != 5 || memcmp (buffer, "path", 4) != 0)
    return;
  if (buffer[4] == 'r' && peer->relay_seen && !peer->direct_seen)
    peer->received_relay++;
  if (buffer[4] == 'd' && peer->direct_seen && !peer->recovered)
    peer->received_direct++;
  if (buffer[4] == 'b' && peer->recovered)
    peer->received_recovered++;
}

static void setup (Peer *peer, gboolean controlling, gboolean relay_first,
                   gboolean expect_relay, gboolean test_recovery,
                   gboolean force_relay, guint turn_port) {
  NiceAddress address;
  peer->expect_relay = expect_relay;
  peer->agent = nice_agent_new_full (NULL, NICE_COMPATIBILITY_RFC5245,
      NICE_AGENT_OPTION_REGULAR_NOMINATION | NICE_AGENT_OPTION_CONSENT_FRESHNESS);
  g_assert_nonnull (g_object_class_find_property (
      G_OBJECT_GET_CLASS (peer->agent), "relay-first"));
  g_object_set (peer->agent, "controlling-mode", controlling, "ice-tcp", FALSE,
      "upnp", FALSE, "force-relay", force_relay, "relay-first", relay_first,
      "relay-recovery", test_recovery,
      "relay-upgrade-timeout",
      relay_first ? 30000u : 0u, NULL);
  peer->stream = nice_agent_add_stream (peer->agent, 1);
  g_assert_true (nice_address_set_from_string (&address, "127.0.0.1"));
  g_assert_true (nice_agent_add_local_address (peer->agent, &address));
  if (turn_port)
    g_assert_true (nice_agent_set_relay_info (peer->agent, peer->stream, 1,
        "127.0.0.1", turn_port, "crossdesk-test", "crossdesk-test-password",
        NICE_RELAY_TYPE_TURN_UDP));
  g_signal_connect (peer->agent, "candidate-gathering-done",
      G_CALLBACK (gathering_done), peer);
  g_signal_connect (peer->agent, "component-state-changed",
      G_CALLBACK (state_changed), peer);
  g_signal_connect (peer->agent, "new-selected-pair-full",
      G_CALLBACK (selected_pair), peer);
  g_assert_true (nice_agent_attach_recv (peer->agent, peer->stream, 1, NULL,
      receive, peer));
  g_assert_true (nice_agent_gather_candidates (peer->agent, peer->stream));
}

static void exchange (Peer *sender, Peer *receiver, gboolean relay_only) {
  gchar *ufrag = NULL;
  gchar *password = NULL;
  g_assert_true (nice_agent_get_local_credentials (sender->agent,
      sender->stream, &ufrag, &password));
  g_assert_true (nice_agent_set_remote_credentials (receiver->agent,
      receiver->stream, ufrag, password));
  g_free (ufrag);
  g_free (password);
  GSList *candidates = nice_agent_get_local_candidates (sender->agent,
      sender->stream, 1);
  GSList *eligible = NULL;
  for (GSList *item = candidates; item; item = item->next) {
    NiceCandidate *candidate = item->data;
    if (!relay_only || candidate->type == NICE_CANDIDATE_TYPE_RELAYED)
      eligible = g_slist_prepend (eligible, candidate);
  }
  g_assert_cmpint (nice_agent_set_remote_candidates (receiver->agent,
      receiver->stream, 1, eligible), >, 0);
  g_slist_free (eligible);
  g_slist_free_full (candidates, (GDestroyNotify) nice_candidate_free);
}

static void pump (void) {
  while (g_main_context_iteration (NULL, FALSE));
  g_usleep (5 * G_TIME_SPAN_MILLISECOND);
}

/* Check scheduling independently of TURN allocation and the peer's own
 * triggered checks. The socket stands in for a freshly signaled relay. */
static void test_relay_check_priority (void) {
  Peer peer = { 0 };
  GError *error = NULL;
  GSocket *relay = g_socket_new (G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_DATAGRAM,
      G_SOCKET_PROTOCOL_UDP, &error);
  g_assert_no_error (error);
  GInetAddress *loopback = g_inet_address_new_loopback (G_SOCKET_FAMILY_IPV4);
  GSocketAddress *bind_address = g_inet_socket_address_new (loopback, 0);
  g_assert_true (g_socket_bind (relay, bind_address, FALSE, &error));
  g_assert_no_error (error);
  GSocketAddress *bound = g_socket_get_local_address (relay, &error);
  g_assert_no_error (error);
  guint relay_port = g_inet_socket_address_get_port (G_INET_SOCKET_ADDRESS (bound));

  setup (&peer, TRUE, TRUE, FALSE, FALSE, FALSE, 0);
  g_object_set (peer.agent, "stun-pacing-timer", 20u, NULL);
  g_assert_true (nice_agent_set_remote_credentials (peer.agent, peer.stream,
      "test-ufrag", "test-password-for-stun-checks"));

  GSList *candidates = NULL;
  for (guint i = 0; i < 48; i++) {
    NiceCandidate *host = nice_candidate_new (NICE_CANDIDATE_TYPE_HOST);
    host->transport = NICE_CANDIDATE_TRANSPORT_UDP;
    host->priority = 0x7effffff - i;
    host->component_id = 1;
    host->stream_id = peer.stream;
    g_snprintf (host->foundation, sizeof (host->foundation), "host-%u", i);
    g_assert_true (nice_address_set_from_string (&host->addr, "127.0.0.1"));
    nice_address_set_port (&host->addr, 42000 + i + (relay_port >= 42000 &&
        relay_port < 42048 ? 48 : 0));
    candidates = g_slist_prepend (candidates, host);
  }

  NiceCandidate *candidate = nice_candidate_new (NICE_CANDIDATE_TYPE_RELAYED);
  candidate->transport = NICE_CANDIDATE_TRANSPORT_UDP;
  candidate->priority = 0x00fffffe;
  candidate->component_id = 1;
  candidate->stream_id = peer.stream;
  g_strlcpy (candidate->foundation, "relay", sizeof (candidate->foundation));
  g_assert_true (nice_address_set_from_string (&candidate->addr, "127.0.0.1"));
  nice_address_set_port (&candidate->addr, relay_port);
  candidates = g_slist_append (candidates, candidate);

  gint64 start = g_get_monotonic_time ();
  g_assert_cmpint (nice_agent_set_remote_candidates (peer.agent, peer.stream,
      1, candidates), ==, 49);
  g_slist_free_full (candidates, (GDestroyNotify) nice_candidate_free);
  while (!(g_socket_condition_check (relay, G_IO_IN) & G_IO_IN) &&
         g_get_monotonic_time () - start < 500 * G_TIME_SPAN_MILLISECOND)
    pump ();
  g_assert_true (g_socket_condition_check (relay, G_IO_IN) & G_IO_IN);
  g_print ("first relay check with 48 higher-priority host candidates: %"
      G_GINT64_FORMAT " ms\n", (g_get_monotonic_time () - start) / 1000);
  g_object_unref (peer.agent);
  g_object_unref (bound);
  g_object_unref (bind_address);
  g_object_unref (loopback);
  g_object_unref (relay);
}

static void send_payload (Peer *peer) {
  if (!peer->ready || (!peer->relay_seen && !peer->direct_seen))
    return;
  const gchar *payload = peer->recovered ? "pathb" :
      peer->direct_seen ? "pathd" : "pathr";
  g_assert_cmpint (nice_agent_send (peer->agent, peer->stream, 1, 5, payload),
      ==, 5);
}

#if defined(__linux__)
/* Drop only the selected direct peer's IPv4 UDP traffic on this test socket.
 * The TURN server sends from other ports, so relay traffic still passes. */
static void block_direct (Peer *peer) {
  NiceCandidate *local = NULL, *remote = NULL;
  g_assert_true (nice_agent_get_selected_pair (peer->agent, peer->stream, 1,
      &local, &remote));
  g_assert_cmpint (local->type, !=, NICE_CANDIDATE_TYPE_RELAYED);
  g_assert_cmpint (remote->type, !=, NICE_CANDIDATE_TYPE_RELAYED);
  GSocket *socket = nice_agent_get_selected_socket (peer->agent, peer->stream, 1);
  g_assert_nonnull (socket);
  struct sock_filter filter[] = {
    BPF_STMT (BPF_LD | BPF_H | BPF_ABS, 0),
    BPF_JUMP (BPF_JMP | BPF_JEQ | BPF_K, nice_address_get_port (&remote->addr), 0, 1),
    BPF_STMT (BPF_RET | BPF_K, 0),
    BPF_STMT (BPF_RET | BPF_K, 0xffffffffu),
  };
  struct sock_fprog program = { G_N_ELEMENTS (filter), filter };
  g_assert_cmpint (setsockopt (g_socket_get_fd (socket), SOL_SOCKET,
      SO_ATTACH_FILTER, &program, sizeof (program)), ==, 0);
  g_object_unref (socket);
}
#endif

static void closed (GObject *object, GAsyncResult *result, gpointer data);

#if defined(__linux__)
static guint host_port (Peer *peer) {
  GSList *candidates = nice_agent_get_local_candidates (peer->agent, peer->stream, 1);
  guint port = 0;
  for (GSList *entry = candidates; entry; entry = entry->next) {
    const NiceCandidate *candidate = entry->data;
    if (candidate->type == NICE_CANDIDATE_TYPE_HOST &&
        candidate->transport == NICE_CANDIDATE_TRANSPORT_UDP) {
      port = nice_address_get_port (&candidate->addr);
      break;
    }
  }
  g_slist_free_full (candidates, (GDestroyNotify) nice_candidate_free);
  g_assert_cmpuint (port, >, 0);
  return port;
}

static void filter_peer_udp (Peer *peer, guint port, gboolean block) {
  GPtrArray *sockets = nice_agent_get_sockets (peer->agent, peer->stream, 1);
  guint matched = 0;
  g_assert_nonnull (sockets);
  for (guint i = 0; i < sockets->len; i++) {
    GSocket *socket = g_ptr_array_index (sockets, i);
    GSocketAddress *address = g_socket_get_local_address (socket, NULL);
    if (G_IS_INET_SOCKET_ADDRESS (address) &&
        g_inet_socket_address_get_port (G_INET_SOCKET_ADDRESS (address)) == host_port (peer)) {
      const int fd = g_socket_get_fd (socket);
      if (block) {
        struct sock_filter filter[] = {
          BPF_STMT (BPF_LD | BPF_H | BPF_ABS, 0),
          BPF_JUMP (BPF_JMP | BPF_JEQ | BPF_K, port, 0, 1),
          BPF_STMT (BPF_RET | BPF_K, 0),
          BPF_STMT (BPF_RET | BPF_K, 0xffffffffu),
        };
        struct sock_fprog program = { G_N_ELEMENTS (filter), filter };
        g_assert_cmpint (setsockopt (fd, SOL_SOCKET, SO_ATTACH_FILTER,
            &program, sizeof (program)), ==, 0);
      } else {
        int unused = 0;
        g_assert_cmpint (setsockopt (fd, SOL_SOCKET, SO_DETACH_FILTER,
            &unused, sizeof (unused)), ==, 0);
      }
      matched++;
    }
    g_clear_object (&address);
  }
  g_ptr_array_unref (sockets);
  g_assert_cmpuint (matched, ==, 1);
}

static void test_late_reprobe (guint turn_port) {
  Peer left = { 0 }, right = { 0 };
  setup (&left, TRUE, TRUE, TRUE, FALSE, FALSE, turn_port);
  setup (&right, FALSE, TRUE, TRUE, FALSE, FALSE, turn_port);
  g_object_set (left.agent, "relay-upgrade-timeout", 1100u,
      "relay-reprobe-interval", 4000u, NULL);
  g_object_set (right.agent, "relay-upgrade-timeout", 1100u,
      "relay-reprobe-interval", 4000u, NULL);
  gint64 deadline = g_get_monotonic_time () + 10 * G_TIME_SPAN_SECOND;
  while ((!left.gathered || !right.gathered) && g_get_monotonic_time () < deadline)
    pump ();
  g_assert_true (left.gathered && right.gathered);
  filter_peer_udp (&left, host_port (&right), TRUE);
  filter_peer_udp (&right, host_port (&left), TRUE);
  exchange (&left, &right, FALSE);
  exchange (&right, &left, FALSE);
  deadline = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while ((!left.received_relay || !right.received_relay) &&
      g_get_monotonic_time () < deadline) {
    send_payload (&left);
    send_payload (&right);
    pump ();
  }
  g_assert_true (left.received_relay && right.received_relay);
  const gint64 relay_live_at = g_get_monotonic_time ();
  while (g_get_monotonic_time () < relay_live_at + 2000 * G_TIME_SPAN_MILLISECOND) {
    send_payload (&left);
    send_payload (&right);
    pump ();
  }
  g_assert_false (left.direct_seen || right.direct_seen);
  filter_peer_udp (&left, host_port (&right), FALSE);
  filter_peer_udp (&right, host_port (&left), FALSE);
  const guint initial_relay_rx = left.received_relay + right.received_relay;
  deadline = relay_live_at + 9 * G_TIME_SPAN_SECOND;
  while ((!left.received_direct || !right.received_direct) &&
      g_get_monotonic_time () < deadline) {
    send_payload (&left);
    send_payload (&right);
    pump ();
  }
  g_assert_true (left.received_direct && right.received_direct);
  g_assert_cmpint (g_get_monotonic_time () - relay_live_at, >=,
      3500 * G_TIME_SPAN_MILLISECOND);
  g_assert_cmpuint (left.received_relay + right.received_relay, >, initial_relay_rx);
  g_assert_cmpuint (left.ready_count, ==, 1);
  g_assert_cmpuint (right.ready_count, ==, 1);
  g_print ("late recheck upgraded continuous relay traffic to direct, READY=%u/%u\n",
      left.ready_count, right.ready_count);
  gboolean left_closed = FALSE, right_closed = FALSE;
  nice_agent_close_async (left.agent, closed, &left_closed);
  nice_agent_close_async (right.agent, closed, &right_closed);
  deadline = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while ((!left_closed || !right_closed) && g_get_monotonic_time () < deadline)
    pump ();
  g_assert_true (left_closed && right_closed);
  g_object_unref (left.agent);
  g_object_unref (right.agent);
}
#endif

static void reopen_punch_pool (Peer *left, Peer *right) {
  const guint64 generation = 1;
  GSList *candidates = nice_agent_get_local_candidates (left->agent, left->stream, 1);
  NiceAddress base;
  nice_address_init (&base);
  for (GSList *item = candidates; item; item = item->next) {
    NiceCandidate *candidate = item->data;
    if (candidate->type == NICE_CANDIDATE_TYPE_HOST &&
        candidate->transport == NICE_CANDIDATE_TRANSPORT_UDP) {
      base = candidate->addr;
      break;
    }
  }
  g_slist_free_full (candidates, (GDestroyNotify) nice_candidate_free);
  g_assert_true (nice_address_is_valid (&base));
  GMainContext *context = g_main_context_default ();
  guint64 previous_id = 0;
  /* A partially built retry must release its sockets before a later open.
   * The final trial would hit the 128-endpoint cap if either stop leaked. */
  const guint socket_counts[] = { 128, 8, 128 };
  for (guint trial = 0; trial < G_N_ELEMENTS (socket_counts); trial++) {
    g_assert_true (g_main_context_acquire (context));
    for (guint i = 0; i < socket_counts[trial]; i++) {
      NiceAddress bound;
      guint64 id = nice_agent_punch_open_v1 (left->agent, left->stream, 1,
          generation, &base, TRUE, &bound);
      g_assert_cmpuint (id, >, previous_id);
      g_assert_cmpuint (nice_address_get_port (&bound), >, 0);
      previous_id = id;
    }
    nice_agent_punch_stop (left->agent, left->stream, 1, generation, FALSE);
    g_main_context_release (context);
  }
  guint left_received = left->received_relay, right_received = right->received_relay;
  gint64 deadline = g_get_monotonic_time () + G_TIME_SPAN_SECOND;
  while ((left->received_relay == left_received || right->received_relay == right_received) &&
         g_get_monotonic_time () < deadline) {
    send_payload (left);
    send_payload (right);
    pump ();
  }
  g_assert_cmpuint (left->received_relay, >, left_received);
  g_assert_cmpuint (right->received_relay, >, right_received);
  g_assert_true (left->ready && right->ready);
  g_print ("punch pool reopened and cleaned up with TURN still selected\n");
}

static void closed (GObject *object, GAsyncResult *result, gpointer data) {
  *(gboolean *) data = TRUE;
}

static void run_case (const gchar *label, guint turn_port, gboolean relay_first,
                      gboolean relay_only, gboolean expect_relay,
                      gboolean test_recovery, gboolean force_relay) {
  Peer left = { 0 }, right = { 0 };
  setup (&left, TRUE, relay_first, expect_relay, test_recovery, force_relay, turn_port);
  setup (&right, FALSE, relay_first, expect_relay, test_recovery, force_relay, turn_port);
  gint64 deadline = g_get_monotonic_time () + 15 * G_TIME_SPAN_SECOND;
  while ((!left.gathered || !right.gathered) && g_get_monotonic_time () < deadline)
    pump ();
  g_assert_true (left.gathered && right.gathered);
  if (relay_only && !force_relay)
    g_object_set (left.agent, "support-renomination", TRUE, NULL);
  exchange (&left, &right, relay_only && !force_relay);
  exchange (&right, &left, relay_only && !force_relay);
  deadline = g_get_monotonic_time () + 8 * G_TIME_SPAN_SECOND;
  gint64 relay_traffic_until = 0;
  while (g_get_monotonic_time () < deadline) {
    send_payload (&left);
    send_payload (&right);
    pump ();
    if (relay_only && left.received_relay && right.received_relay) {
      if (!relay_traffic_until)
        relay_traffic_until = g_get_monotonic_time () + 1500 * G_TIME_SPAN_MILLISECOND;
      if (g_get_monotonic_time () > relay_traffic_until)
        break;
    }
    if (!relay_only && left.received_direct && right.received_direct)
      break;
  }
  g_assert_true (left.ready && right.ready);
  g_assert_cmpuint (left.ready_count, ==, 1);
  g_assert_cmpuint (right.ready_count, ==, 1);
  if (expect_relay)
    g_assert_true (left.received_relay && right.received_relay);
  if (relay_only)
    g_assert_false (left.direct_seen || right.direct_seen);
  else
    g_assert_true (left.received_direct && right.received_direct);
  if (relay_only && !force_relay)
    reopen_punch_pool (&left, &right);
  g_print ("%s relay=%u/%u direct=%u/%u READY=%u/%u\n", label,
      left.received_relay, right.received_relay, left.received_direct,
      right.received_direct, left.ready_count, right.ready_count);
#if defined(__linux__)
  if (test_recovery) {
    gint64 loss_start = g_get_monotonic_time ();
    block_direct (&left);
    block_direct (&right);
    g_assert_cmpint (nice_agent_send (left.agent, left.stream, 1, 5, "pathd"), ==, 5);
    g_assert_cmpint (nice_agent_send (right.agent, right.stream, 1, 5, "pathd"), ==, 5);
    gint64 proof_deadline = g_get_monotonic_time () + 100 * G_TIME_SPAN_MILLISECOND;
    guint received_direct = left.received_direct + right.received_direct;
    while (g_get_monotonic_time () < proof_deadline)
      pump ();
    g_assert_cmpuint (left.received_direct + right.received_direct, ==, received_direct);
    deadline = g_get_monotonic_time () + 40 * G_TIME_SPAN_SECOND;
    while ((!left.received_recovered || !right.received_recovered) &&
           g_get_monotonic_time () < deadline) {
      /* Consent expiry temporarily stops application sends on direct. */
      if (left.recovered) send_payload (&left);
      if (right.recovered) send_payload (&right);
      pump ();
    }
    g_assert_true (left.received_recovered && right.received_recovered);
    g_assert_cmpuint (left.ready_count, ==, 1);
    g_assert_cmpuint (right.ready_count, ==, 1);
    g_print ("recovered relay=%u/%u READY=%u/%u time_ms=%" G_GINT64_FORMAT "\n",
        left.received_recovered, right.received_recovered, left.ready_count,
        right.ready_count, (g_get_monotonic_time () - loss_start) / 1000);
  }
#endif
  gboolean left_closed = FALSE, right_closed = FALSE;
  nice_agent_close_async (left.agent, closed, &left_closed);
  nice_agent_close_async (right.agent, closed, &right_closed);
  deadline = g_get_monotonic_time () + 10 * G_TIME_SPAN_SECOND;
  while ((!left_closed || !right_closed) && g_get_monotonic_time () < deadline)
    pump ();
  g_assert_true (left_closed && right_closed);
  g_object_unref (left.agent);
  g_object_unref (right.agent);
}

int main (int argc, char **argv) {
  g_assert_cmpint (argc, ==, 2);
  guint64 port = g_ascii_strtoull (argv[1], NULL, 10);
  g_assert_cmpuint (port, >, 0);
  g_assert_cmpuint (port, <=, 65535);
  test_relay_check_priority ();
  run_case ("relay then direct", (guint) port, TRUE, FALSE, TRUE, FALSE, FALSE);
  run_case ("relay only", (guint) port, TRUE, TRUE, TRUE, FALSE, FALSE);
  run_case ("forced relay", (guint) port, TRUE, TRUE, TRUE, FALSE, TRUE);
  run_case ("direct without TURN", 0, TRUE, FALSE, FALSE, FALSE, FALSE);
  run_case ("legacy direct", (guint) port, FALSE, FALSE, FALSE, FALSE, FALSE);
#if defined(__linux__)
  test_late_reprobe ((guint) port);
  run_case ("relay, direct, then direct blocked", (guint) port, TRUE, FALSE, TRUE, TRUE, FALSE);
#endif
  return 0;
}
