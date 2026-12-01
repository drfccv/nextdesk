import { tr } from './Localization';
import { MobileTheme, MobileIcon } from './MobileWidgets';
import { MobileController } from './MobileController';
import { NetworkStatistics, Traffic } from './ControllerModels';

/**
 * Live network diagnostics. The panel owns its own clock and state: mutating the
 * shared controller object from the session view did not rebuild this subtree, so
 * the numbers only changed after closing and reopening the sheet.
 */
@Component
export struct NetworkPanel {
  controller?: MobileController;
  @State private video: Traffic = { inbound: -1, outbound: -1, loss: -1 };
  @State private audio: Traffic = { inbound: -1, outbound: -1, loss: -1 };
  @State private data: Traffic = { inbound: -1, outbound: -1, loss: -1 };
  @State private total: Traffic = { inbound: -1, outbound: -1, loss: -1 };
  @State private fps: string = '—';
  @State private resolution: string = '—';
  @State private latency: string = '—';
  @State private rtt: string = '—';
  @State private mode: number = -1;
  @State private encrypted: boolean = false;
  @State private encoder: string = '—';
  @State private decoder: string = '—';
  @State private local: string = '';
  @State private remote: string = '';
  @State private expanded: boolean = false;
  private timer: number = -1;

  aboutToAppear(): void {
    this.refresh();
    this.timer = setInterval(() => this.refresh(), 250);
  }

  aboutToDisappear(): void {
    if (this.timer >= 0) { clearInterval(this.timer); this.timer = -1; }
  }

  private blank(): Traffic { return { inbound: -1, outbound: -1, loss: -1 }; }

  private refresh(): void {
    const controller = this.controller;
    const now = controller?.now() ?? 0;
    const report = controller?.network.current(now);
    this.video = report?.video ?? this.blank();
    this.audio = report?.audio ?? this.blank();
    this.data = report?.data ?? this.blank();
    this.total = report?.total ?? this.blank();
    this.fps = `${controller?.network.fps(now) ?? '—'}`;
    this.resolution = controller?.state.hasFrame ? `${controller.state.width} × ${controller.state.height}` : '—';
    this.latency = NetworkStatistics.delay(controller?.network.latency(now) ?? -1);
    this.rtt = NetworkStatistics.delay(now - (controller?.network.rttTime ?? 0) < 3000 ? controller?.network.rtt ?? -1 : -1);
    this.mode = report?.mode ?? -1;
    this.encrypted = report?.srtp === true;
    this.encoder = controller?.network.remoteEncoder || '—';
    this.decoder = report?.decoder || '—';
    this.local = report?.localEndpoint ?? '';
    this.remote = report?.remoteEndpoint ?? '';
  }

  private rateRow(label: string, traffic: Traffic): void {}
  @Builder
  RateRow(label: string, traffic: Traffic) {
    Row({ space: 4 }) {
      Text(label).fontSize(12).fontColor(MobileTheme.ink).width(48)
      Text(NetworkStatistics.rate(traffic.inbound)).fontSize(12).layoutWeight(1).textAlign(TextAlign.End)
      Text(NetworkStatistics.rate(traffic.outbound)).fontSize(12).layoutWeight(1).textAlign(TextAlign.End)
      Text(NetworkStatistics.loss(traffic.loss)).fontSize(12).width(46).textAlign(TextAlign.End)
    }.width('100%').constraintSize({ minHeight: 26 })
  }

  @Builder
  Detail(label: string, value: string) {
    Row() {
      Text(label).fontSize(12).fontColor(MobileTheme.secondary).layoutWeight(1)
      Text(value).fontSize(12)
    }.width('100%').constraintSize({ minHeight: 26 })
  }

  build() {
    Column() {
      Row({ space: 4 }) {
        Text('').width(48)
        Text(tr('接收')).fontSize(11).fontColor(MobileTheme.secondary).layoutWeight(1).textAlign(TextAlign.End)
        Text(tr('发送')).fontSize(11).fontColor(MobileTheme.secondary).layoutWeight(1).textAlign(TextAlign.End)
        Text(tr('丢包率')).fontSize(11).minFontSize(8).maxFontSize(11).maxLines(2)
          .fontColor(MobileTheme.secondary).width(46).textAlign(TextAlign.End)
      }.padding({ left: 4, right: 4 }).height(24).width('100%')
      Column() {
        this.RateRow(tr('视频'), this.video)
        this.RateRow(tr('音频'), this.audio)
        this.RateRow(tr('数据'), this.data)
        this.RateRow(tr('合计'), this.total)
      }.width('100%')
      Divider().strokeWidth(0.5).color(MobileTheme.line).margin({ top: 2, bottom: 2 })
      this.Detail(tr('帧率'), `${this.fps} FPS`)
      this.Detail(tr('分辨率'), this.resolution)
      this.Detail(tr('画面延时'), this.latency)
      this.Detail(tr('传输/解码'), `${(this.controller?.state.netMs ?? -1).toFixed(0)} / ${(this.controller?.state.decodeMs ?? -1).toFixed(0)} ms`)
      this.Detail(tr('连接延时（RTT）'), this.rtt)
      if (this.mode === 0 && this.local && this.remote) {
        Row({ space: 4 }) {
          Text(tr('连接方式')).fontSize(12).fontColor(MobileTheme.secondary).layoutWeight(1)
          Text(tr('P2P 直连')).fontSize(12).fontColor(MobileTheme.blue)
          MobileIcon({ name: 'chevron', iconExtent: 13, color: MobileTheme.blue })
            .rotate({ angle: this.expanded ? 90 : 0 })
        }.width('100%').constraintSize({ minHeight: 28 })
          .onClick(() => { this.expanded = !this.expanded; })
        if (this.expanded) {
          this.Detail(tr('本端地址'), this.local)
          this.Detail(tr('对端地址'), this.remote)
        }
      } else {
        this.Detail(tr('连接方式'), this.mode === 1 ? tr('TURN 中继') : '—')
      }
      this.Detail(tr('媒体加密'), this.encrypted ? tr('SRTP 已启用') : tr('未启用'))
      this.Detail(tr('被控端编码器'), this.encoder)
      this.Detail(tr('控制端解码器'), this.decoder)
    }.width('100%')
  }
}
