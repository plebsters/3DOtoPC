// Steam.cs - add converted games to Steam as non-Steam games, with their
// covers as library art, so they show in the Steam library and Big Picture.
//
// Steam keeps non-Steam games in userdata\<user>\config\shortcuts.vdf (binary
// KeyValues: 0x00 = a section, 0x01 = text, 0x02 = 32-bit number, 0x08 = end
// of section) and their pictures in config\grid\<id>p.png (the tall library
// picture). The id is CRC-32 of exe + name with the top bit set, as Steam
// makes it. Steam reads the file when it starts and writes it when it quits,
// so it must not be running while the file changes.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using Microsoft.Win32;

namespace TdoLauncher;

public static class Steam
{
    sealed class Node
    {
        public byte Type;            // 0 section, 1 text, 2 number
        public string Key = "";
        public string Text = "";
        public int Number;
        public List<Node> Kids = new();
        public Node? Get(string k) => Kids.FirstOrDefault(n => n.Key.Equals(k, StringComparison.OrdinalIgnoreCase));
        public void Set(string k, string v) { var n = Get(k) ?? Add(new Node { Type = 1, Key = k }); n.Type = 1; n.Text = v; }
        public void Set(string k, int v) { var n = Get(k) ?? Add(new Node { Type = 2, Key = k }); n.Type = 2; n.Number = v; }
        Node Add(Node n) { Kids.Add(n); return n; }
    }

    public static bool IsRunning() => Process.GetProcessesByName("steam").Length > 0;

    static string? SteamDir()
    {
        try
        {
            using var k = Registry.CurrentUser.OpenSubKey(@"Software\Valve\Steam");
            if (k?.GetValue("SteamPath") is string p && Directory.Exists(p)) return p.Replace('/', '\\');
        }
        catch { }
        foreach (var p in new[] { @"C:\Program Files (x86)\Steam", @"C:\Program Files\Steam" })
            if (Directory.Exists(p)) return p;
        return null;
    }

    /// The config folders of the Steam accounts on this PC (usually one).
    public static List<string> UserConfigDirs()
    {
        var list = new List<string>();
        string? s = SteamDir();
        if (s == null) return list;
        string ud = Path.Combine(s, "userdata");
        if (!Directory.Exists(ud)) return list;
        foreach (var d in Directory.GetDirectories(ud))
            if (ulong.TryParse(Path.GetFileName(d), out ulong id) && id != 0) list.Add(Path.Combine(d, "config"));
        return list;
    }

    static uint Crc32(byte[] data)
    {
        uint crc = 0xFFFFFFFF;
        foreach (byte b in data)
        {
            crc ^= b;
            for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xEDB88320u & (uint)-(int)(crc & 1));
        }
        return ~crc;
    }

    public static uint AppId(string exeQuoted, string name) => Crc32(Encoding.UTF8.GetBytes(exeQuoted + name)) | 0x80000000;

    // ---- binary KeyValues
    static Node Read(byte[] b)
    {
        int pos = 0;
        string Str()
        {
            int start = pos;
            while (pos < b.Length && b[pos] != 0) ++pos;
            string s = Encoding.UTF8.GetString(b, start, pos - start);
            ++pos;
            return s;
        }
        Node Section(string key)
        {
            var n = new Node { Type = 0, Key = key };
            while (pos < b.Length)
            {
                byte t = b[pos++];
                if (t == 8) break;
                string k = Str();
                switch (t)
                {
                    case 0: n.Kids.Add(Section(k)); break;
                    case 1: n.Kids.Add(new Node { Type = 1, Key = k, Text = Str() }); break;
                    case 2: n.Kids.Add(new Node { Type = 2, Key = k, Number = BitConverter.ToInt32(b, pos) }); pos += 4; break;
                    default: throw new InvalidDataException($"shortcuts.vdf: unknown field type {t}");
                }
            }
            return n;
        }
        var root = new Node { Type = 0 };
        root.Kids.AddRange(Section("").Kids);
        return root;
    }

    static void Write(BinaryWriter w, Node n)
    {
        foreach (var k in n.Kids)
        {
            w.Write(k.Type);
            w.Write(Encoding.UTF8.GetBytes(k.Key)); w.Write((byte)0);
            if (k.Type == 0) { Write(w, k); w.Write((byte)8); }
            else if (k.Type == 1) { w.Write(Encoding.UTF8.GetBytes(k.Text)); w.Write((byte)0); }
            else w.Write(k.Number);
        }
    }

    /// Adds (or updates) the games in every Steam account's shortcuts; copies
    /// their covers as library pictures. How many games were written.
    public static int Add(IEnumerable<Game> games, out string message)
    {
        var dirs = UserConfigDirs();
        if (dirs.Count == 0) { message = "Steam doesn't seem to be installed (no Steam user folder found)."; return 0; }
        var list = games.ToList();
        int written = 0;
        foreach (string cfg in dirs)
        {
            string file = Path.Combine(cfg, "shortcuts.vdf");
            Node root;
            try { root = File.Exists(file) ? Read(File.ReadAllBytes(file)) : new Node { Type = 0 }; }
            catch (Exception ex) { message = $"Couldn't read {file}: {ex.Message}"; return 0; }
            var shortcuts = root.Get("shortcuts");
            if (shortcuts == null) { shortcuts = new Node { Type = 0, Key = "shortcuts" }; root.Kids.Add(shortcuts); }

            foreach (var g in list)
            {
                string exe = "\"" + g.ExePath + "\"";
                // the entry for this game's exe, if it was added before
                var entry = shortcuts.Kids.FirstOrDefault(e => e.Type == 0 &&
                    string.Equals(e.Get("Exe")?.Text ?? e.Get("exe")?.Text, exe, StringComparison.OrdinalIgnoreCase));
                if (entry == null)
                {
                    int next = shortcuts.Kids.Select(e => int.TryParse(e.Key, out int i) ? i + 1 : 0).DefaultIfEmpty(0).Max();
                    entry = new Node { Type = 0, Key = next.ToString() };
                    shortcuts.Kids.Add(entry);
                }
                uint id = AppId(exe, g.Name);
                entry.Set("appid", unchecked((int)id));
                entry.Set("AppName", g.Name);
                entry.Set("Exe", exe);
                entry.Set("StartDir", "\"" + g.Folder + "\"");
                entry.Set("icon", g.ExePath);
                entry.Set("ShortcutPath", "");
                entry.Set("LaunchOptions", entry.Get("LaunchOptions")?.Text ?? "");
                entry.Set("IsHidden", 0);
                entry.Set("AllowDesktopConfig", 1);
                entry.Set("AllowOverlay", 1);
                entry.Set("OpenVR", 0);
                entry.Set("Devkit", 0);
                entry.Set("DevkitGameID", "");
                entry.Set("DevkitOverrideAppID", 0);
                if (entry.Get("LastPlayTime") == null) entry.Set("LastPlayTime", 0);
                entry.Set("FlatpakAppID", "");
                var tags = entry.Get("tags");
                if (tags == null) { tags = new Node { Type = 0, Key = "tags" }; entry.Kids.Add(tags); }
                if (!tags.Kids.Any(t => t.Text == "3DO")) tags.Set(tags.Kids.Count.ToString(), "3DO");

                if (GameLibrary.FindCoverFile(g.Folder) is { } cover)
                {
                    try
                    {
                        string grid = Path.Combine(cfg, "grid");
                        Directory.CreateDirectory(grid);
                        File.Copy(cover, Path.Combine(grid, $"{id}p{Path.GetExtension(cover).ToLowerInvariant()}"), true);
                    }
                    catch { }
                }
                ++written;
            }
            try
            {
                if (File.Exists(file)) File.Copy(file, file + ".bak", true);   // the one before, just in case
                using var ms = new MemoryStream();
                using (var w = new BinaryWriter(ms, Encoding.UTF8, true))
                {
                    w.Write((byte)0); w.Write(Encoding.UTF8.GetBytes("shortcuts")); w.Write((byte)0);
                    Write(w, shortcuts);
                    w.Write((byte)8);
                    w.Write((byte)8);
                }
                File.WriteAllBytes(file, ms.ToArray());
            }
            catch (Exception ex) { message = $"Couldn't write {file}: {ex.Message}"; return 0; }
        }
        written /= dirs.Count;
        message = written == 1 ? $"{list[0].Name} is in your Steam library." : $"{written} games are in your Steam library.";
        return written;
    }
}
