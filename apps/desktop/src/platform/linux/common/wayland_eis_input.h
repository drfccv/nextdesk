#ifndef NEXTDESK_WAYLAND_EIS_INPUT_H_
#define NEXTDESK_WAYLAND_EIS_INPUT_H_

#include <cstdint>
#include <memory>
#include <string>

namespace crossdesk {

// A single sender owned by the capture session. Input calls and dispatch are
// serialized because libei contexts are not thread-safe.
class WaylandEisInput {
 public:
  static bool Available();
  // Takes ownership of fd regardless of success.
  static std::shared_ptr<WaylandEisInput> Open(int fd, std::string mapping_id,
                                               bool keyboard, bool pointer);
  ~WaylandEisInput();
  bool Poll();
  void Shutdown();
  bool Key(uint32_t code, bool down);
  bool Button(uint32_t code, bool down);
  bool Move(double x_fraction, double y_fraction);
  bool Scroll(uint32_t axis, int32_t steps);

 private:
  struct Impl;
  explicit WaylandEisInput(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

}  // namespace crossdesk

#endif
