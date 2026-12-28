using System;
using System.Collections.Generic;
using System.Text;
using System.Text.RegularExpressions;
using SkiaSharp;
using Svg.Skia;

namespace Autofish.Services;

/// <summary>
/// 用 Svg.Skia 把 SVG 栅格化为 PNG 位图。
/// WinUI 自带的 SvgImageSource（Direct2D SVG）不支持 &lt;text&gt; 与 CSS class 样式，
/// github-readme-stats 这类带文字的统计卡片只能渲染出底框（两条黑条 / 纯白）；
/// 这里同时做 CSS 静态化（去掉 animation、把“动画从透明开始”的 opacity:0 还原为可见）。
/// </summary>
public static class SvgRasterizer
{
    private const double TargetWidth = 1020;
    private const double MaxScale = 2.0;

    /// <summary>SVG 字节 → PNG 字节；解析或渲染失败时返回 null（调用方回退到原 SvgImageSource）。</summary>
    public static byte[]? TryRasterize(byte[] svgBytes)
    {
        try
        {
            var raw = Encoding.UTF8.GetString(svgBytes);
            var sanitized = SanitizeSvg(raw);
            var background = ParseRootBackground(sanitized);
            var svg = new SKSvg();
            using var ms = new System.IO.MemoryStream(Encoding.UTF8.GetBytes(sanitized));
            var picture = svg.Load(ms);
            if (picture == null) return null;
            var cull = picture.CullRect;
            if (cull.Width <= 0 || cull.Height <= 0) return null;

            var scale = Math.Max(1.0, Math.Min(MaxScale, TargetWidth / cull.Width));
            var info = new SKImageInfo(
                (int)Math.Ceiling(cull.Width * scale),
                (int)Math.Ceiling(cull.Height * scale));
            if (info.Width <= 0 || info.Height <= 0 || info.Width > 8192 || info.Height > 8192) return null;

            using var bitmap = new SKBitmap(info);
            using (var canvas = new SKCanvas(bitmap))
            {
                canvas.Clear(background);
                canvas.Scale((float)scale);
                canvas.Translate(-cull.Left, -cull.Top);
                canvas.DrawPicture(picture);
            }
            using var image = SKImage.FromBitmap(bitmap);
            using var data = image.Encode(SKEncodedImageFormat.Png, 90);
            return data?.ToArray();
        }
        catch
        {
            return null;
        }
    }

    /// <summary>去掉 SVG 里的 CSS 动画并还原动画起点隐藏的静态样式（不改变正常静态 SVG）。</summary>
    private static string SanitizeSvg(string svg)
    {
        svg = RemoveAtBlocks(svg, "@keyframes");
        svg = Regex.Replace(svg, @"<style[^>]*>(.*?)</style>",
            m => "<style>" + CleanCss(m.Groups[1].Value) + "</style>",
            RegexOptions.Singleline | RegexOptions.IgnoreCase);
        svg = Regex.Replace(svg, @"animation(?:-[a-z-]+)?\s*:\s*[^;""']+;?", "", RegexOptions.IgnoreCase);
        return svg;
    }

    private static string RemoveAtBlocks(string svg, string token)
    {
        int idx = 0;
        while ((idx = svg.IndexOf(token, idx, StringComparison.OrdinalIgnoreCase)) >= 0)
        {
            int open = svg.IndexOf('{', idx);
            if (open < 0) break;
            int depth = 0, close = -1;
            for (int i = open; i < svg.Length; i++)
            {
                if (svg[i] == '{') depth++;
                else if (svg[i] == '}')
                {
                    depth--;
                    if (depth == 0) { close = i; break; }
                }
            }
            if (close < 0) break;
            svg = svg.Remove(idx, close - idx + 1);
        }
        return svg;
    }

    private static string CleanCss(string css)
    {
        var sb = new StringBuilder();
        int i = 0;
        while (i < css.Length)
        {
            int open = css.IndexOf('{', i);
            if (open < 0) { sb.Append(css.AsSpan(i)); break; }
            int depth = 0, close = -1;
            for (int k = open; k < css.Length; k++)
            {
                if (css[k] == '{') depth++;
                else if (css[k] == '}')
                {
                    depth--;
                    if (depth == 0) { close = k; break; }
                }
            }
            if (close < 0) { sb.Append(css.AsSpan(i)); break; }
            var prelude = css[i..open];
            var body = css[(open + 1)..close];
            if (prelude.TrimStart().StartsWith("@"))
            {
                sb.Append(prelude).Append('{').Append(CleanCss(body)).Append('}');
            }
            else
            {
                bool hadAnim = Regex.IsMatch(body, @"animation\s*:", RegexOptions.IgnoreCase);
                var kept = new List<string>();
                foreach (var d in body.Split(';'))
                {
                    var t = d.Trim();
                    if (t.Length == 0) continue;
                    if (Regex.IsMatch(t, @"^animation(-[a-z-]+)?\s*:", RegexOptions.IgnoreCase)) continue;
                    if (Regex.IsMatch(t, @"^transition(-[a-z-]+)?\s*:", RegexOptions.IgnoreCase)) continue;
                    if (hadAnim && Regex.IsMatch(t, @"^opacity\s*:\s*0(?:\.0+)?$", RegexOptions.IgnoreCase))
                    {
                        kept.Add("opacity: 1");
                        continue;
                    }
                    kept.Add(t);
                }
                sb.Append(prelude).Append('{').Append(string.Join("; ", kept)).Append('}');
            }
            i = close + 1;
        }
        return sb.ToString();
    }

    private static SKColor ParseRootBackground(string svg)
    {
        var m = Regex.Match(svg, @"<svg\b[^>]*?\bstyle\s*=\s*(?:""([^""]*)""|'([^']*)')",
            RegexOptions.Singleline | RegexOptions.IgnoreCase);
        if (!m.Success) return SKColors.Transparent;
        var style = m.Groups[1].Success ? m.Groups[1].Value : m.Groups[2].Value;
        var bm = Regex.Match(style, @"background(?:-color)?\s*:\s*([^;]+)", RegexOptions.IgnoreCase);
        if (!bm.Success) return SKColors.Transparent;
        var val = bm.Groups[1].Value.Trim();
        if (SKColor.TryParse(val, out var c)) return c;
        return SKColors.Transparent;
    }
}
