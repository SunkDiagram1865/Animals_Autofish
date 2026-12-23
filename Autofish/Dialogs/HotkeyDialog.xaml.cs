using System;
using System.Collections.Generic;
using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Windows.System;
using Windows.UI.Core;

namespace Autofish.Dialogs;

public sealed partial class HotkeyDialog : ContentDialog
{
    public string CapturedKey { get; private set; } = "";

    public HotkeyDialog(string which, string current)
    {
        InitializeComponent();
        Title = which switch { "stop" => "停止热键", "focus" => "专注模式热键", _ => "开始热键" };
        CurrentText.Text = "当前：" + current;
        IsPrimaryButtonEnabled = false;
        Opened += (_, _) =>
        {
            try { CaptureBox.Focus(FocusState.Programmatic); } catch { }
        };
    }

    private void CaptureBox_Tapped(object sender, TappedRoutedEventArgs e)
    {
        try { CaptureBox.Focus(FocusState.Programmatic); } catch { }
    }

    private void CaptureBox_GotFocus(object sender, RoutedEventArgs e)
    {
        KeyTip.Text = string.IsNullOrEmpty(CapturedKey) ? "按下新按键…" : "已捕获，点击「保存」生效";
    }

    private void CaptureBox_LostFocus(object sender, RoutedEventArgs e)
    {
        if (string.IsNullOrEmpty(CapturedKey)) KeyTip.Text = "单击此处开始捕获";
    }

    private void RootPanel_PreviewKeyDown(object sender, KeyRoutedEventArgs e)
    {
        e.Handled = true;
        var key = e.Key;

        if (key == VirtualKey.Escape)
        {
            CapturedKey = "";
            Hide();
            return;
        }

        if (key is VirtualKey.Control or VirtualKey.Shift or VirtualKey.Menu or VirtualKey.LeftWindows or VirtualKey.RightWindows)
            return;

        string? baseName = KeyName(key);
        if (string.IsNullOrEmpty(baseName)) return;

        var parts = new List<string>();
        if (IsDown(VirtualKey.Control)) parts.Add("Ctrl");
        if (IsDown(VirtualKey.Menu)) parts.Add("Alt");
        if (IsDown(VirtualKey.Shift)) parts.Add("Shift");
        parts.Add(baseName);

        CapturedKey = string.Join("+", parts);
        KeyText.Text = CapturedKey;
        KeyTip.Text = "已捕获，点击「保存」生效";
        IsPrimaryButtonEnabled = true;
    }

    private static bool IsDown(VirtualKey key)
    {
        try
        {
            return (InputKeyboardSource.GetKeyStateForCurrentThread(key) & CoreVirtualKeyStates.Down) == CoreVirtualKeyStates.Down;
        }
        catch
        {
            return false;
        }
    }

    private static string? KeyName(VirtualKey key)
    {
        if (key >= VirtualKey.F1 && key <= VirtualKey.F24)
            return "F" + ((int)key - (int)VirtualKey.F1 + 1);
        if (key >= VirtualKey.A && key <= VirtualKey.Z)
            return ((char)('A' + ((int)key - (int)VirtualKey.A))).ToString();
        if (key >= VirtualKey.Number0 && key <= VirtualKey.Number9)
            return ((int)key - (int)VirtualKey.Number0).ToString();
        if (key >= VirtualKey.NumberPad0 && key <= VirtualKey.NumberPad9)
            return "Num" + ((int)key - (int)VirtualKey.NumberPad0);

        return key switch
        {
            VirtualKey.Space => "Space",
            VirtualKey.Enter => "Enter",
            VirtualKey.Tab => "Tab",
            VirtualKey.Back => "Backspace",
            VirtualKey.Delete => "Delete",
            VirtualKey.Insert => "Insert",
            VirtualKey.Home => "Home",
            VirtualKey.End => "End",
            VirtualKey.PageUp => "PageUp",
            VirtualKey.PageDown => "PageDown",
            VirtualKey.Up => "Up",
            VirtualKey.Down => "Down",
            VirtualKey.Left => "Left",
            VirtualKey.Right => "Right",
            _ => null
        };
    }
}
