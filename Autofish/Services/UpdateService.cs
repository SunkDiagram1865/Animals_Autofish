using System;
using System.Net;
using System.Net.Http;
using System.Text.Json.Nodes;
using System.Threading;
using System.Threading.Tasks;
using Autofish.Models;

namespace Autofish.Services;

public sealed record UpdateInfo(string Tag, string Url);

/// <summary>GitHub 更新检查（最新 Release；无 Release 时回退 tags 中版本号最高的一项）。</summary>
public static class UpdateService
{
    public const string RepoUrl = "https://github.com/SunkDiagram1865/Animals_Autofish";
    private const string ReleasesApi = "https://api.github.com/repos/SunkDiagram1865/Animals_Autofish/releases/latest";
    private const string TagsApi = "https://api.github.com/repos/SunkDiagram1865/Animals_Autofish/tags?per_page=100";

    private static readonly HttpClient Http = CreateHttp();

    private static HttpClient CreateHttp()
    {
        var client = new HttpClient { Timeout = TimeSpan.FromSeconds(12) };
        client.DefaultRequestHeaders.UserAgent.ParseAdd("Animals-Autofish/" + AppDefaults.AppVersion);
        return client;
    }

    /// <summary>读取最新版本信息；无可用版本时返回 null，HTTP/网络错误抛出异常。</summary>
    public static async Task<UpdateInfo?> FetchLatestAsync(CancellationToken ct = default)
    {
        using var resp = await Http.GetAsync(ReleasesApi, ct);
        if (resp.IsSuccessStatusCode)
        {
            var root = JsonNode.Parse(await resp.Content.ReadAsStringAsync(ct)) as JsonObject;
            var tag = JsonHelpers.GetString(root, "tag_name", "");
            var url = JsonHelpers.GetString(root, "html_url", "");
            if (!string.IsNullOrWhiteSpace(tag))
            {
                return new UpdateInfo(tag, string.IsNullOrWhiteSpace(url) ? RepoUrl + "/releases" : url);
            }
        }
        else if (resp.StatusCode != HttpStatusCode.NotFound)
        {
            throw new InvalidOperationException($"GitHub 返回 HTTP {(int)resp.StatusCode}");
        }

        using var tagsResp = await Http.GetAsync(TagsApi, ct);
        if (!tagsResp.IsSuccessStatusCode)
            throw new InvalidOperationException($"GitHub 返回 HTTP {(int)tagsResp.StatusCode}");

        string bestTag = "";
        var best = new Version(0, 0, 0);
        if (JsonNode.Parse(await tagsResp.Content.ReadAsStringAsync(ct)) is JsonArray arr)
        {
            foreach (var item in arr)
            {
                if (item is not JsonObject o) continue;
                var tag = JsonHelpers.GetString(o, "name", "");
                if (string.IsNullOrWhiteSpace(tag)) continue;
                var v = ParseVersion(tag);
                if (bestTag.Length == 0 || v > best)
                {
                    best = v;
                    bestTag = tag;
                }
            }
        }
        if (string.IsNullOrWhiteSpace(bestTag)) return null;
        return new UpdateInfo(bestTag, RepoUrl + "/tree/" + Uri.EscapeDataString(bestTag));
    }

    /// <summary>把 "v1.2.1" / "1.2" / "v1.2.1-beta" 解析成可比较的 Version。</summary>
    public static Version ParseVersion(string text)
    {
        var s = (text ?? "").Trim().TrimStart('v', 'V');
        int cut = s.IndexOfAny(new[] { '-', '+' });
        if (cut >= 0) s = s.Substring(0, cut);
        var parts = s.Split('.');
        int major = 0, minor = 0, build = 0;
        if (parts.Length > 0) int.TryParse(parts[0], out major);
        if (parts.Length > 1) int.TryParse(parts[1], out minor);
        if (parts.Length > 2) int.TryParse(parts[2], out build);
        return new Version(major, minor, build);
    }

    public static bool IsNewer(string latestTag)
        => ParseVersion(latestTag) > ParseVersion(AppDefaults.AppVersion);
}
