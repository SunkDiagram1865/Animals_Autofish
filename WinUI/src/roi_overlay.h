// 识别框游戏内覆盖层：在游戏窗口上方绘制 5 个识别区域方框，并支持鼠标直接拖动调试。
// 拖动方框 = 移动，拖动 8 个白色小方块 = 缩放；坐标按 0~1 比例保存，换分辨率自动适配。
// 分层窗口（UpdateLayeredWindow）不带 WS_EX_TRANSPARENT，靠 per-pixel alpha 命中测试让
// alpha=0 的区域鼠标穿透到游戏，仅框/把手/标签/提示条接收鼠标；WS_EX_NOACTIVATE 不抢焦点。
// 窗口与绘制全部在 worker 线程里完成（窗口线程亲和），主线程只通过请求状态通信。
#pragma once
#include <windows.h>
#include <map>
#include <string>
#include "config.h"

namespace roi_overlay {

// 覆盖层当前状态快照（供 HTTP GET /api/roi/overlay 读取，线程安全）。
struct Snapshot {
    bool active = false;
    int width = 0;
    int height = 0;
    bool edited = false;          // 自打开覆盖层以来是否被拖动过
    unsigned long long edit_seq = 0;
    std::map<std::string, Roi> roi;
};

// 在游戏窗口客户区上方开始显示覆盖层（并记录当前 ROI）。
void start(HWND game, const std::map<std::string, Roi>& roi);
// 外部（恢复默认/面板打开）设置 ROI 并重绘，同时清除「已编辑」标记。
void update(const std::map<std::string, Roi>& roi);
// 轮询刷新：跟随游戏窗口移动/缩放，最小化时隐藏。由 UI 定时器每 ~100ms 调用。
void tick();
// 关闭并销毁覆盖层。
void stop();
bool active();
// 读取当前覆盖层状态（含被拖动后的最新 ROI 与游戏窗口尺寸），线程安全。
Snapshot snapshot();

// 以归一化增量模拟一次拖动/缩放（handle: -1=移动，0..7=8 个把手；供自检与远程调试）。
// 返回是否真正改动了 ROI。
bool apply_drag(const std::string& key, int handle, double dx, double dy);

} // namespace roi_overlay
