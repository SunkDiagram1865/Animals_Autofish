// 屏幕上方提示卡片：替代旧版 ui/dialogs.py::_Toast 的独立置顶 Toplevel。
// 覆盖旧版全部场景：站位提醒（开始时 3.2s 自动消失）、鱼桶满 / 鱼饵不足 / 其它暂停
// （常驻）、脚本已停止（常驻）、脚本提示（error 常驻）。由引擎在对应事件直接触发，
// 不依赖前端轮询。分层窗口 WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_LAYERED|WS_EX_NOACTIVATE：
// 置顶、无边框、不抢焦点；常驻卡片点击或按任意键关闭，自动消失卡片到点关闭。
// 窗口与绘制在专用 worker 线程完成，外部线程只通过请求状态通信。
#pragma once
#include <string>

namespace toast_overlay {

struct Snapshot {
    bool active = false;                 // 当前是否有提示卡片在屏幕上
    unsigned long long seq = 0;          // 最近一次请求序号
    unsigned long long shown = 0;        // 累计显示次数
    std::wstring title;
    std::wstring body;
    int auto_ms = 0;                     // >0 自动消失毫秒数，0 表示常驻
    bool key_hint = true;                // 是否显示「按任意键或点击关闭」
};

// 显示（或替换）提示卡片。线程安全，可从任意线程调用。
//   auto_ms  : 0 = 常驻（点击/按键关闭）；>0 = 显示该毫秒数后自动消失
//   key_hint : 是否在卡片底部显示关闭提示（自动消失的站位提醒为 false）
void show(const std::wstring& title, const std::wstring& body,
          const std::wstring& icon = L"\uE7BA", int auto_ms = 0, bool key_hint = true);
// 关闭提示卡片。
void hide();
bool active();
Snapshot snapshot();

} // namespace toast_overlay
