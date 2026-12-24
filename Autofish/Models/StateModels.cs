using System;
using System.IO;
using System.Text.Json.Nodes;
using Microsoft.UI.Xaml.Media;

namespace Autofish.Models;

/// <summary>路径工具：单文件发布时 AppContext.BaseDirectory 指向 %TEMP% 解压目录，真实 exe 目录要用 Environment.ProcessPath。</summary>
public static class AppPaths
{
    public static string ExeDir
    {
        get
        {
            try
            {
                var path = Environment.ProcessPath;
                if (!string.IsNullOrEmpty(path))
                {
                    var dir = Path.GetDirectoryName(path);
                    if (!string.IsNullOrEmpty(dir)) return dir;
                }
            }
            catch
            {
                // 忽略，回退 BaseDirectory
            }
            return AppContext.BaseDirectory.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
        }
    }

    /// <summary>在 exe 同目录与 BaseDirectory（单文件解压目录）两处查找 Assets 文件。</summary>
    public static string? FindAsset(string fileName)
    {
        string[] roots = { ExeDir, AppContext.BaseDirectory };
        foreach (var root in roots)
        {
            try
            {
                var candidate = Path.Combine(root, "Assets", fileName);
                if (File.Exists(candidate)) return candidate;
            }
            catch
            {
                // 继续尝试下一个位置
            }
        }
        return null;
    }
}

public enum ToastKind
{
    Info,
    Success,
    Error
}

public static class AppDefaults
{
    public const string AppTitle = "猛兽派对自动钓鱼";
    public const string AppVersion = "v1.3.4";

    public static readonly string[] QualityNames = { "标准", "非凡", "稀有", "史诗", "传奇" };
    public static readonly int[] QualityFixedPct = { 51, 23, 16, 6, 4 };

    // Label/ColorHex 与引擎 config.cpp 的 roi_label_cn / roi_color_hex 一一对应
    public sealed record RoiDef(string Key, string Label, string Desc, string ColorHex, double[] Def);

    public static readonly RoiDef[] RoiDefs =
    {
        new("exclaim", "感叹号识别区", "鱼上钩时屏幕中央的感叹号", "#FFD400", new[] { 0.40, 0.33, 0.60, 0.58 }),
        new("catch_banner", "钓到鱼提示区", "「你钓到了」的顶部提示", "#FF5A5A", new[] { 0.30, 0.02, 0.70, 0.20 }),
        new("sys_msg", "系统提示区(鱼桶满/饵不足/逃跑)", "鱼桶满 / 鱼饵不足 / 逃跑提示", "#4FC3F7", new[] { 0.25, 0.27, 0.75, 0.36 }),
        new("extend_dialog", "延时弹窗区", "房间到时间后的延续对话框", "#B388FF", new[] { 0.36, 0.33, 0.64, 0.60 }),
        new("bottom_hint", "底部按键提示区", "「按住蓄力 / 收线」等底部提示", "#69F0AE", new[] { 0.35, 0.74, 0.65, 0.97 })
    };

    /// <summary>恢复默认识别区域用的配置补丁。</summary>
    public static JsonObject DefaultRoiPatch()
    {
        var roi = new JsonObject();
        foreach (var r in RoiDefs)
        {
            var arr = new JsonArray();
            foreach (var d in r.Def) arr.Add(d);
            roi[r.Key] = arr;
        }
        return new JsonObject { ["roi"] = roi };
    }
}

public static class JsonHelpers
{
    public static string GetString(JsonObject? o, string key, string def = "")
    {
        if (o != null && o.TryGetPropertyValue(key, out var v) && v is JsonValue jv && jv.TryGetValue<string>(out var s))
            return s;
        return def;
    }

    public static int GetInt(JsonObject? o, string key, int def = 0)
    {
        if (o != null && o.TryGetPropertyValue(key, out var v) && v is JsonValue jv)
        {
            if (jv.TryGetValue<int>(out var i)) return i;
            if (jv.TryGetValue<double>(out var d)) return (int)Math.Round(d);
        }
        return def;
    }

    public static double GetDouble(JsonObject? o, string key, double def = 0)
    {
        if (o != null && o.TryGetPropertyValue(key, out var v) && v is JsonValue jv)
        {
            if (jv.TryGetValue<double>(out var d)) return d;
            if (jv.TryGetValue<int>(out var i)) return i;
        }
        return def;
    }

    public static bool GetBool(JsonObject? o, string key, bool def = false)
    {
        if (o != null && o.TryGetPropertyValue(key, out var v) && v is JsonValue jv && jv.TryGetValue<bool>(out var b))
            return b;
        return def;
    }

    public static JsonObject GetObject(JsonObject? o, string key)
    {
        if (o != null && o.TryGetPropertyValue(key, out var v) && v is JsonObject jo)
            return jo;
        return new JsonObject();
    }

    public static double[] GetDoubleArray(JsonObject? o, string key, double[] def)
    {
        if (o != null && o.TryGetPropertyValue(key, out var v) && v is JsonArray arr && arr.Count >= def.Length)
        {
            var result = new double[def.Length];
            for (int i = 0; i < def.Length; i++)
            {
                if (arr[i] is JsonValue jv && jv.TryGetValue<double>(out var d)) result[i] = d;
                else if (arr[i] is JsonValue iv && iv.TryGetValue<int>(out var n)) result[i] = n;
                else return def;
            }
            return result;
        }
        return def;
    }
}

public static class ThemeState
{
    /// <summary>当前实际生效的深浅色（由 MainWindow 在切换主题时更新）。</summary>
    public static bool Dark { get; set; } = true;
}

public static class UiBrushes
{
    public static SolidColorBrush Quality(int idx) => new(idx switch
    {
        _ when ThemeState.Dark => idx switch
        {
            0 => Windows.UI.Color.FromArgb(255, 0x9C, 0xA3, 0xAF),
            1 => Windows.UI.Color.FromArgb(255, 0x6C, 0xCB, 0x5F),
            2 => Windows.UI.Color.FromArgb(255, 0x7C, 0xC4, 0xFF),
            3 => Windows.UI.Color.FromArgb(255, 0xB9, 0x9A, 0xFF),
            _ => Windows.UI.Color.FromArgb(255, 0xFB, 0xBF, 0x24)
        },
        _ => idx switch
        {
            0 => Windows.UI.Color.FromArgb(255, 0x6B, 0x72, 0x80),
            1 => Windows.UI.Color.FromArgb(255, 0x0E, 0x70, 0x0E),
            2 => Windows.UI.Color.FromArgb(255, 0x0F, 0x6C, 0xBD),
            3 => Windows.UI.Color.FromArgb(255, 0x7C, 0x3A, 0xED),
            _ => Windows.UI.Color.FromArgb(255, 0xB4, 0x53, 0x09)
        }
    });

    public static SolidColorBrush Accent => new(ThemeState.Dark
        ? Windows.UI.Color.FromArgb(255, 0x60, 0xCD, 0xFF)
        : Windows.UI.Color.FromArgb(255, 0x00, 0x5F, 0xB8));

    public static SolidColorBrush Dim => new(ThemeState.Dark
        ? Windows.UI.Color.FromArgb(255, 0x9C, 0xA3, 0xAF)
        : Windows.UI.Color.FromArgb(255, 0x6B, 0x72, 0x80));

    public static SolidColorBrush Warn => new(ThemeState.Dark
        ? Windows.UI.Color.FromArgb(255, 0xFB, 0xBF, 0x24)
        : Windows.UI.Color.FromArgb(255, 0xB4, 0x53, 0x09));

    public static SolidColorBrush Error => new(ThemeState.Dark
        ? Windows.UI.Color.FromArgb(255, 0xFF, 0x99, 0xA4)
        : Windows.UI.Color.FromArgb(255, 0xC4, 0x2B, 0x1C));
}

public sealed class FishRow
{
    public string Time { get; set; } = "";
    public string Quality { get; set; } = "";
    public string Name { get; set; } = "";
    public double Weight { get; set; }

    public string WeightText => Weight.ToString("0.##");

    public int QualityIndex
    {
        get
        {
            int idx = Array.IndexOf(AppDefaults.QualityNames, Quality);
            return idx < 0 ? 0 : idx;
        }
    }

    public SolidColorBrush QualityBrush => UiBrushes.Quality(QualityIndex);
}
