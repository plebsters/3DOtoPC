// CompatNotes.cs - what the compatibility list says about a game: its status
// (playable, partly working, stalls), how far testing got, how closely it
// matched the console, and what the 60 fps option does for it. The list is the wiki's Game-compatibility.md, shipped
// next to the launcher by Build-App.bat (no network).
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;

namespace TdoLauncher;

public sealed record CompatNote(string Game, string Status, string Reached, string Match, string Fps60 = "")
{
    /// One line for the footer: "🟢 Playable · Title screen · 98% like the console · 60 fps: ✅ Plays well"
    public string Line => string.Join("  ·  ", new[] { Status, Reached, Match.Length > 0 ? Match + " like the console" : "",
                                                      Fps60.Length > 0 ? "60 fps: " + Fps60 : "" }
                                              .Where(s => s.Length > 0));
}

public static class CompatNotes
{
    static Dictionary<string, CompatNote>? _byKey;

    static IEnumerable<string> Candidates()
    {
        string b = AppContext.BaseDirectory;
        yield return Path.Combine(b, "Game-compatibility.md");
        // run from a build folder: the source tree's wiki
        for (string? d = b; d != null; d = Path.GetDirectoryName(d.TrimEnd(Path.DirectorySeparatorChar)))
            yield return Path.Combine(d, "wiki", "Game-compatibility.md");
    }

    /// Letters and digits only, lower case: "Gex (Japan)" and "GEX" meet as "gex".
    static string Key(string s)
    {
        var sb = new StringBuilder();
        foreach (char c in s) if (char.IsLetterOrDigit(c)) sb.Append(char.ToLowerInvariant(c));
        return sb.ToString();
    }

    static void Load()
    {
        _byKey = new Dictionary<string, CompatNote>();
        string? file = Candidates().FirstOrDefault(File.Exists);
        if (file == null) return;
        try
        {
            bool inGames = false;
            foreach (string raw in File.ReadLines(file))
            {
                string line = raw.Trim();
                if (line.StartsWith("| Game |", StringComparison.Ordinal)) { inGames = true; continue; }
                if (!inGames || !line.StartsWith("|") || line.StartsWith("|---")) continue;
                var cells = line.Trim('|').Split('|').Select(c => c.Trim()).ToArray();
                if (cells.Length < 3 || cells[0].Length == 0) continue;
                var note = new CompatNote(cells[0], cells[1], cells[2], cells.Length > 3 ? cells[3] : "", cells.Length > 4 ? cells[4] : "");
                _byKey.TryAdd(Key(note.Game), note);
            }
        }
        catch { }
    }

    /// The list's entry for a game, by its name (or the name it was converted
    /// with): the same name, or the list's name with a subtitle after " - " or
    /// ":" left out. Null when the list doesn't have it.
    public static CompatNote? For(Game g)
    {
        if (_byKey == null) Load();
        if (_byKey!.Count == 0) return null;
        foreach (string name in new[] { g.ConvertedName, g.Name }.Where(n => !string.IsNullOrWhiteSpace(n)).Select(n => n!.Replace('_', ' ')))
        {
            string k = Key(name);
            if (k.Length == 0) continue;
            if (_byKey.TryGetValue(k, out var exact)) return exact;
            // "Escape from Monster Manor" for "Escape from Monster Manor - A Terrifying Hunt for the Undead"
            foreach (var n in _byKey.Values)
            {
                int cut = n.Game.IndexOfAny(new[] { ':' });
                int dash = n.Game.IndexOf(" - ", StringComparison.Ordinal);
                if (dash >= 0 && (cut < 0 || dash < cut)) cut = dash;
                if (cut > 0 && Key(n.Game[..cut]) == k) return n;
            }
            // "SlamNJam" for "Slam 'n Jam '95": the list's name starting with it
            // (long enough not to be a guess), the shortest such name
            if (k.Length >= 6 &&
                _byKey.Where(kv => kv.Key.StartsWith(k, StringComparison.Ordinal)).OrderBy(kv => kv.Key.Length).FirstOrDefault() is { Value: { } pre })
                return pre;
        }
        return null;
    }
}
