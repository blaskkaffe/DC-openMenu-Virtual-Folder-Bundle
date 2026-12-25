using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;

namespace GDMENUCardManager.Core.Audio
{
    /// <summary>
    /// The songs of the menu. A folder MUSIC on the SD card with MP3 files, in folders if wanted, is put into the menu disc: the console
    /// only sees the disc image that is mounted, never the card's own files. On the disc a song is MUSIC/xxxxxxxx.MP3, named by the CRC32
    /// of its sound so that a starred song stays starred when others come or go, without its tags (a cover picture in one would only have
    /// to be read past). MUSIC/MUSIC.LST has a line for each: file, seconds, folder, artist, title, with tabs between, ASCII.
    /// openMenu reads it in backend/radio_list.c.
    /// </summary>
    public static class MusicFolder
    {
        public const string FolderName = "MUSIC";
        public const string ListName = "MUSIC.LST";
        public const int MaxSongs = 999;

        /// <summary>The whole menu disc: 504150 sectors, less the gaps, the sound track and the directories.</summary>
        public const long MaxDiscBytes = 1_000_000_000;

        public class Song
        {
            public string Path;
            public string Folder = "";
            public string Artist = "";
            public string Title = "";
            public int Track;
            public double Seconds;
            public long Start, End; // the sound's bytes in the file
            public string DiscName;
        }

        public class Result
        {
            public List<Song> Songs = new List<Song>();
            public List<string> Skipped = new List<string>(); // files that are not MP3 inside
        }

        /// <summary>The card's MUSIC folder, in any case, or null.</summary>
        public static string Find(string sdPath)
        {
            if (string.IsNullOrEmpty(sdPath) || !Directory.Exists(sdPath))
                return null;
            return Directory.EnumerateDirectories(sdPath)
                .FirstOrDefault(d => string.Equals(Path.GetFileName(d), FolderName, StringComparison.OrdinalIgnoreCase));
        }

        /// <summary>The MP3 files of the folder and the folders in it.</summary>
        public static List<string> Files(string folder)
        {
            var all = new List<string>();
            if (folder == null)
                return all;
            var todo = new Stack<string>();
            todo.Push(folder);
            while (todo.Count > 0)
            {
                var dir = todo.Pop();
                foreach (var f in Directory.EnumerateFiles(dir))
                    if (f.EndsWith(".mp3", StringComparison.OrdinalIgnoreCase) && !Path.GetFileName(f).StartsWith("."))
                        all.Add(f); // "._name.mp3" is what macOS leaves next to a file
                foreach (var d in Directory.EnumerateDirectories(dir))
                    if (!Path.GetFileName(d).StartsWith(".") && (File.GetAttributes(d) & FileAttributes.ReparsePoint) == 0)
                        todo.Push(d);
            }
            return all;
        }

        public static long Size(string folder) => Files(folder).Sum(f => new FileInfo(f).Length);

        /// <summary>The songs in the order of the list. Files that are not MP3 inside are in Skipped.</summary>
        public static Result Scan(string folder)
        {
            var result = new Result();
            foreach (var f in Files(folder))
            {
                var song = Read(f);
                if (song == null)
                {
                    result.Skipped.Add(Path.GetRelativePath(folder, f));
                    continue;
                }
                var dir = Path.GetRelativePath(folder, Path.GetDirectoryName(f));
                song.Folder = dir == "." ? "" : Ascii(dir.Replace(Path.DirectorySeparatorChar, '/').Replace("/", " - "), 47);
                result.Songs.Add(song);
            }
            if (result.Songs.Count > MaxSongs)
                throw new InvalidDataException($"The MUSIC folder has {result.Songs.Count} songs. The menu can take {MaxSongs}.");
            // An album is in the order of its track numbers; a folder of songs from anywhere (numbers more than once, or missing) by file name.
            result.Songs = result.Songs.GroupBy(s => s.Folder)
                .OrderBy(g => g.Key.Length > 0).ThenBy(g => g.Key, StringComparer.OrdinalIgnoreCase).ThenBy(g => g.Key, StringComparer.Ordinal)
                .SelectMany(g =>
                {
                    bool album = g.All(s => s.Track > 0) && g.Select(s => s.Track).Distinct().Count() == g.Count();
                    return g.OrderBy(s => album ? s.Track : 0).ThenBy(s => Path.GetFileName(s.Path), StringComparer.OrdinalIgnoreCase);
                }).ToList();
            return result;
        }

        // ---- the songs' own track ----

        /// <summary>
        /// The songs are a track of the menu disc of their own, so a save that does not change them can leave the file on the card (it is
        /// moved into the new menu's folder) instead of writing up to a gigabyte again. The file does not depend on where on the disc it
        /// lies. It holds MUSIC.IDX (what is in the file, and the key of the folder it was made from; written last, so half a file is never
        /// taken for a whole one), the songs, and MUSIC.LST, each from the start of a sector.
        /// </summary>
        public class Track
        {
            public string Key;
            public long Bytes;
            public List<(string Name, long Size)> Files = new List<(string, long)>();
        }

        public const string TrackFileName = "track05.iso";
        private const string IndexName = "MUSIC.IDX";
        private const string IndexHead = "#MUSICTRACK 1 ";
        private const int Sector = 2048;

        private static long Sectors(long bytes) => (bytes + Sector - 1) / Sector * Sector;

        /// <summary>Changes with every song that is added, removed, renamed or edited; null without MP3 files. Reads no file.</summary>
        public static string Key(string folder)
        {
            var files = Files(folder);
            if (files.Count == 0)
                return null;
            var text = new StringBuilder(IndexHead);
            // a FAT card knows the time of a file to two seconds
            foreach (var line in files.Select(f => new FileInfo(f)).Select(f => Path.GetRelativePath(folder, f.FullName).Replace(Path.DirectorySeparatorChar, '/') + "\t" +
                         f.Length + "\t" + f.LastWriteTimeUtc.Ticks / (2 * TimeSpan.TicksPerSecond)).OrderBy(l => l, StringComparer.Ordinal))
                text.Append(line).Append('\n');
            using (var sha = System.Security.Cryptography.SHA256.Create())
                return BitConverter.ToString(sha.ComputeHash(Encoding.UTF8.GetBytes(text.ToString()))).Replace("-", "");
        }

        /// <summary>The track in this file if it is whole and was made from songs with this key, else null.</summary>
        public static Track Open(string path, string key)
        {
            if (key == null || !File.Exists(path))
                return null;
            try
            {
                using (var f = File.OpenRead(path))
                {
                    var head = new byte[Sector];
                    if (!Fill(f, head))
                        return null;
                    var first = Encoding.ASCII.GetString(head).Split('\n')[0].Split(' '); // #MUSICTRACK 1 key bytes indexBytes
                    if (first.Length != 5 || first[0] + " " + first[1] + " " != IndexHead || first[2] != key || !long.TryParse(first[3], out long bytes) ||
                        !int.TryParse(first[4], out int size) || bytes != f.Length || size < Sector || size % Sector != 0 || size > 1 << 20)
                        return null;
                    var all = new byte[size];
                    f.Position = 0;
                    if (!Fill(f, all))
                        return null;
                    var track = new Track { Key = key, Bytes = bytes };
                    long at = 0;
                    foreach (var line in Encoding.ASCII.GetString(all).Split('\n').Skip(1).TakeWhile(l => l != "#END"))
                    {
                        var part = line.Split('\t');
                        if (part.Length != 2 || !long.TryParse(part[1], out long n) || n <= 0)
                            return null;
                        track.Files.Add((part[0], n));
                        at += Sectors(n);
                    }
                    return at == bytes && track.Files.Count > 2 && track.Files[0].Name == IndexName && track.Files[track.Files.Count - 1].Name == ListName ? track : null;
                }
            }
            catch (IOException)
            {
                return null; // it is made again
            }
        }

        /// <summary>
        /// Writes the track. Null, and no file, when there is no song. Throws when the songs do not fit beside the rest of the menu disc: the
        /// save stops before the card is touched.
        /// </summary>
        public static Track Write(string folder, string path, long rest)
        {
            var key = Key(folder); // before the songs are read: a change meanwhile is seen by the next save
            var result = Scan(folder);
            if (result.Songs.Count == 0)
                return null;
            CheckRoom(rest, result.Songs.Sum(s => s.End - s.Start));

            var track = new Track { Key = key };
            int indexSize = (int)Sectors(200 + 30L * (result.Songs.Count + 2)); // "XXXXXXXX.MP3", a tab and the size: 24 at most
            track.Files.Add((IndexName, indexSize));
            var list = new StringBuilder("#MUSIC 1\n");
            var written = new HashSet<string>();
            using (var to = new FileStream(path, FileMode.Create, FileAccess.ReadWrite))
            {
                to.SetLength(indexSize);
                foreach (var s in result.Songs)
                {
                    long at = Sectors(to.Length);
                    to.Position = at;
                    CopySound(s, to);
                    if (written.Add(s.DiscName))
                        track.Files.Add((s.DiscName, s.End - s.Start));
                    else
                        to.SetLength(at); // the same song twice: one file, two lines
                    list.Append(s.DiscName).Append('\t').Append((int)Math.Round(s.Seconds)).Append('\t').Append(s.Folder).Append('\t')
                        .Append(s.Artist).Append('\t').Append(s.Title).Append('\n');
                }
                var text = Encoding.ASCII.GetBytes(list.ToString());
                track.Files.Add((ListName, text.Length));
                to.Position = Sectors(to.Length);
                to.Write(text, 0, text.Length);
                track.Bytes = Sectors(to.Length);
                to.SetLength(track.Bytes);
                to.Flush(true);

                var index = new StringBuilder(IndexHead).Append(key).Append(' ').Append(track.Bytes).Append(' ').Append(indexSize).Append('\n');
                foreach (var f in track.Files)
                    index.Append(f.Name).Append('\t').Append(f.Size).Append('\n');
                var head = Encoding.ASCII.GetBytes(index.Append("#END\n").ToString());
                if (head.Length > indexSize)
                    throw new InvalidDataException("The list of songs is too long.");
                to.Position = 0;
                to.Write(head, 0, head.Length);
            }
            return track;
        }

        /// <summary>Throws when songs of this size do not fit beside the rest of the menu disc.</summary>
        public static void CheckRoom(long rest, long need)
        {
            if (rest + need > MaxDiscBytes)
                throw new InvalidDataException(
                    $"The songs in the MUSIC folder are {need / 1_000_000} MB, but the menu disc only has room for {Math.Max(0, MaxDiscBytes - rest) / 1_000_000} MB. " +
                    "Take some songs out of the folder and save again.");
        }

        private static void CopySound(Song s, Stream to)
        {
            uint crc = 0xFFFFFFFF;
            using (var from = File.OpenRead(s.Path))
            {
                from.Position = s.Start;
                var buffer = new byte[1 << 18];
                long left = s.End - s.Start;
                while (left > 0)
                {
                    int n = from.Read(buffer, 0, (int)Math.Min(left, buffer.Length));
                    if (n == 0)
                        throw new EndOfStreamException("Could not read " + s.Path);
                    for (int i = 0; i < n; i++)
                        crc = CrcTable[(crc ^ buffer[i]) & 0xFF] ^ (crc >> 8);
                    to.Write(buffer, 0, n);
                    left -= n;
                }
            }
            s.DiscName = (crc ^ 0xFFFFFFFF).ToString("X8") + ".MP3";
        }

        // ---- reading an MP3 ----

        /// <summary>Tags, length and where the sound is; null when it is not an MP3 the console plays.</summary>
        public static Song Read(string path)
        {
            var s = new Song { Path = path };
            using (var file = new BufferedStream(File.OpenRead(path), 1 << 16))
            {
                s.End = file.Length;
                ReadId3v2(file, s);
                ReadId3v1(file, s);
                if (!WalkFrames(file, s))
                    return null;
            }
            if (s.Title.Length == 0)
                TitleFromName(s);
            return s;
        }

        private static void ReadId3v2(Stream f, Song s)
        {
            var h = new byte[10];
            while (true) // more than one is possible
            {
                f.Position = s.Start;
                if (f.Length - s.Start < 10 || !Fill(f, h) || h[0] != 'I' || h[1] != 'D' || h[2] != '3')
                    return;
                int size = (h[6] & 127) << 21 | (h[7] & 127) << 14 | (h[8] & 127) << 7 | (h[9] & 127);
                long end = s.Start + 10 + size;
                int version = h[3];
                int idLen = version == 2 ? 3 : 4;
                long at = s.Start + 10;
                if ((h[5] & 0x40) != 0 && version >= 3) // an extended header
                {
                    var x = new byte[4];
                    f.Position = at;
                    if (!Fill(f, x))
                        return;
                    at += version == 4 ? SyncSafe(x, 0) : BigEndian(x, 0) + 4L;
                }
                var frame = new byte[version == 2 ? 6 : 10];
                while (at + frame.Length < end && at + frame.Length <= f.Length)
                {
                    f.Position = at;
                    if (!Fill(f, frame) || frame[0] == 0)
                        break;
                    var id = Encoding.ASCII.GetString(frame, 0, idLen);
                    long len = version == 2 ? frame[3] << 16 | frame[4] << 8 | frame[5] : version == 4 ? SyncSafe(frame, 4) : BigEndian(frame, 4);
                    at += frame.Length;
                    if (len <= 0 || at + len > end || at + len > f.Length)
                        break;
                    if (len < 4096 && (id == "TIT2" || id == "TT2" || id == "TPE1" || id == "TP1" || id == "TRCK" || id == "TRK"))
                    {
                        var body = new byte[len];
                        if (!Fill(f, body))
                            break;
                        var text = Id3Text(body);
                        if (id.StartsWith("TI") || id == "TT2")
                            s.Title = Ascii(text, 47);
                        else if (id.StartsWith("TP"))
                            s.Artist = Ascii(text, 47);
                        else
                            int.TryParse(new string(text.TakeWhile(char.IsDigit).ToArray()), out s.Track);
                    }
                    at += len;
                }
                s.Start = Math.Min(end + ((h[5] & 0x10) != 0 ? 10 : 0), f.Length);
            }
        }

        private static string Id3Text(byte[] b)
        {
            var body = b.Skip(1).ToArray();
            string text;
            switch (b[0])
            {
                case 1: // UTF-16 with a mark
                    text = body.Length >= 2 && body[0] == 0xFE && body[1] == 0xFF ? Encoding.BigEndianUnicode.GetString(body, 2, body.Length - 2)
                         : body.Length >= 2 && body[0] == 0xFF && body[1] == 0xFE ? Encoding.Unicode.GetString(body, 2, body.Length - 2)
                         : Encoding.Unicode.GetString(body);
                    break;
                case 2: text = Encoding.BigEndianUnicode.GetString(body); break;
                case 3: text = Encoding.UTF8.GetString(body); break;
                default: text = Encoding.Latin1.GetString(body); break;
            }
            int zero = text.IndexOf('\0'); // more than one value: the first
            return zero > 0 ? text.Substring(0, zero) : text.Trim('\0');
        }

        private static void ReadId3v1(Stream f, Song s)
        {
            if (s.End - s.Start < 128)
                return;
            var t = new byte[128];
            f.Position = s.End - 128;
            if (!Fill(f, t) || t[0] != 'T' || t[1] != 'A' || t[2] != 'G')
                return;
            s.End -= 128;
            if (s.Title.Length == 0)
                s.Title = Ascii(Encoding.Latin1.GetString(t, 3, 30).Split('\0')[0], 47);
            if (s.Artist.Length == 0)
                s.Artist = Ascii(Encoding.Latin1.GetString(t, 33, 30).Split('\0')[0], 47);
            if (s.Track == 0 && t[125] == 0)
                s.Track = t[126];
        }

        private static readonly int[] Rates1 = { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 };
        private static readonly int[] Rates2 = { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 };
        private static readonly int[] Hz = { 44100, 48000, 32000 };

        /// <summary>The length in bytes and seconds of the frame with this header; false when it is not Layer III.</summary>
        private static bool Frame(byte[] h, out int bytes, out double seconds)
        {
            bytes = 0;
            seconds = 0;
            int version = h[1] >> 3 & 3, rate = h[2] >> 4, hz = h[2] >> 2 & 3;
            if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0 || version == 1 || (h[1] >> 1 & 3) != 1 || rate == 0 || rate == 15 || hz == 3)
                return false;
            int samples = version == 3 ? 1152 : 576;
            int freq = Hz[hz] >> (version == 3 ? 0 : version == 2 ? 1 : 2);
            bytes = samples / 8 * (version == 3 ? Rates1[rate] : Rates2[rate]) * 1000 / freq + (h[2] >> 1 & 1);
            seconds = (double)samples / freq;
            return true;
        }

        /// <summary>From frame to frame: the length also of a file with a changing bit rate. Moves Start to the first one.</summary>
        private static bool WalkFrames(Stream f, Song s)
        {
            var h = new byte[4];
            long at = s.Start, last = -1;
            bool found = false;
            double total = 0;
            int lost = 0;
            while (at + 4 <= s.End)
            {
                f.Position = at;
                if (!Fill(f, h))
                    break;
                if (Frame(h, out int n, out double sec) && at + n <= s.End && (last == at || Follows(f, at + n, s.End)))
                {
                    if (!found)
                    {
                        found = true;
                        s.Start = at;
                    }
                    total += sec;
                    at += n;
                    last = at;
                    lost = 0;
                }
                else
                {
                    at++;
                    if (++lost > (found ? 1 << 16 : 1 << 18)) // an APE tag, or no music at all
                        break;
                }
            }
            if (last > 0)
                s.End = last;
            s.Seconds = total;
            return found && total > 0.5;
        }

        /// <summary>A frame's header is only 11 fixed bits: the next one has to be there too.</summary>
        private static bool Follows(Stream f, long at, long end)
        {
            var h = new byte[4];
            f.Position = at;
            return at + 4 > end ? at == end : Fill(f, h) && Frame(h, out _, out _);
        }

        /// <summary>"03 - Artist - Title.mp3", "03. Title.mp3" ...</summary>
        private static void TitleFromName(Song s)
        {
            var name = Path.GetFileNameWithoutExtension(s.Path).Replace('_', ' ').Trim();
            int digits = name.TakeWhile(char.IsDigit).Count();
            if (digits > 0 && digits <= 3 && digits < name.Length)
            {
                var rest = name.Substring(digits).TrimStart(' ', '.', '-', ')');
                bool number = name[digits] == '.' || name[digits] == '-' || name[digits] == ')' || name.Substring(digits).StartsWith(" - ") || digits == 2;
                if (number && rest.Length > 0)
                {
                    if (s.Track == 0)
                        s.Track = int.Parse(name.Substring(0, digits), CultureInfo.InvariantCulture);
                    name = rest;
                }
            }
            int dash = name.IndexOf(" - ", StringComparison.Ordinal);
            if (dash > 0 && s.Artist.Length == 0)
            {
                s.Artist = Ascii(name.Substring(0, dash), 47);
                name = name.Substring(dash + 3);
            }
            s.Title = Ascii(name, 47);
            if (s.Title.Length == 0)
                s.Title = "Song";
        }

        /// <summary>What the menu's font can show: accents off, no control characters.</summary>
        public static string Ascii(string text, int max)
        {
            var b = new StringBuilder();
            foreach (char c in text.Replace("ß", "ss").Replace("æ", "ae").Replace("Æ", "Ae").Replace("ø", "o").Replace("Ø", "O").Replace("œ", "oe")
                         .Replace('\u2019', '\'').Replace('\u2018', '\'').Replace('\u201C', '"').Replace('\u201D', '"').Replace('\u2013', '-').Replace('\u2014', '-')
                         .Replace("\u2026", "...").Normalize(NormalizationForm.FormD))
            {
                if (CharUnicodeInfo.GetUnicodeCategory(c) == UnicodeCategory.NonSpacingMark)
                    continue;
                b.Append(c < 32 ? ' ' : c < 127 ? c : '?');
            }
            var s = b.ToString().Trim();
            if (s.Length > 0 && s.All(c => c == '?' || c == ' '))
                return ""; // Japanese and others: the file name may be better
            return s.Length > max ? s.Substring(0, max).TrimEnd() : s;
        }

        private static bool Fill(Stream f, byte[] b)
        {
            int n = 0, k;
            while (n < b.Length && (k = f.Read(b, n, b.Length - n)) > 0)
                n += k;
            return n == b.Length;
        }

        private static int SyncSafe(byte[] b, int at) => (b[at] & 127) << 21 | (b[at + 1] & 127) << 14 | (b[at + 2] & 127) << 7 | (b[at + 3] & 127);
        private static long BigEndian(byte[] b, int at) => (long)b[at] << 24 | (long)b[at + 1] << 16 | (long)b[at + 2] << 8 | b[at + 3];

        private static readonly uint[] CrcTable = Enumerable.Range(0, 256).Select(i =>
        {
            uint c = (uint)i;
            for (int k = 0; k < 8; k++)
                c = (c & 1) != 0 ? 0xEDB88320 ^ (c >> 1) : c >> 1;
            return c;
        }).ToArray();
    }
}
