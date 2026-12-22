using System.Collections.Generic;
using Autofish.Services;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;

namespace Autofish.Dialogs;

/// <summary>
/// 历史记录选择对话框：按日期倒序列出日志文件，每项是一个整行按钮，点击即关闭并回传文件名。
/// （返回当前实时内容由页面顶部的「返回当前日志 / 返回当前统计」提示条负责，此处不再列「当前日志」。）
/// </summary>
public sealed partial class HistoryDialog : ContentDialog
{
    /// <summary>选中的历史文件名；空串=取消。</summary>
    public string PickedKey { get; private set; } = "";

    /// <summary>当前列表条目数（自检用）。</summary>
    public int ItemCount => FilesPanel.Children.Count;

    public HistoryDialog(IReadOnlyList<AppStore.LogHistoryFile> files)
    {
        InitializeComponent();
        foreach (var f in files)
            AddItem(f.Display, f.Name);
        if (files.Count == 0)
            AddItem("（暂无历史文件）", "");
    }

    private void AddItem(string content, string key)
    {
        var btn = new Button
        {
            Content = content,
            HorizontalAlignment = HorizontalAlignment.Stretch,
            HorizontalContentAlignment = HorizontalAlignment.Left,
            IsEnabled = key.Length > 0,
            Tag = key
        };
        btn.Click += (_, _) =>
        {
            if (key.Length == 0) return;
            PickedKey = key;
            Hide();
        };
        FilesPanel.Children.Add(btn);
    }

    /// <summary>自检辅助：按 key 模拟点击对应条目（与真实点击走同一逻辑）。</summary>
    public void TestSelect(string key)
    {
        PickedKey = key;
        Hide();
    }
}
