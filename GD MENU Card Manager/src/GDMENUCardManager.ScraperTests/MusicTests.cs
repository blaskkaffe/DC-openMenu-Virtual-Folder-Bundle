/* The MUSIC folder: tags, lengths, order, what is written for the menu disc. Made of MP3 frames without a sound in them. */
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using GDMENUCardManager.Core.Audio;

static class MusicTests
{
    // `n` frames of 128 kbit/s, 44.1 kHz: 417 bytes and 1152 samples each
    static byte[] Frames(int n, byte fill = 0)
    {
        var b = new byte[417 * n];
        for (int i = 0; i < n; i++)
        {
            b[417 * i] = 0xFF; b[417 * i + 1] = 0xFB; b[417 * i + 2] = 0x90;
            for (int k = 4; k < 417; k++)
                b[417 * i + k] = fill;
        }
        return b;
    }

    static byte[] Id3(params (string id, byte[] body)[] frames)
    {
        var all = frames.SelectMany(f => Encoding.ASCII.GetBytes(f.id)
            .Concat(new[] { (byte)(f.body.Length >> 24), (byte)(f.body.Length >> 16), (byte)(f.body.Length >> 8), (byte)f.body.Length, (byte)0, (byte)0 }).Concat(f.body)).ToArray();
        int n = all.Length + 20; // padding
        return Encoding.ASCII.GetBytes("ID3").Concat(new byte[] { 3, 0, 0, (byte)(n >> 21 & 127), (byte)(n >> 14 & 127), (byte)(n >> 7 & 127), (byte)(n & 127) })
            .Concat(all).Concat(new byte[20]).ToArray();
    }

    static byte[] Utf16(string s) => new byte[] { 1, 0xFF, 0xFE }.Concat(Encoding.Unicode.GetBytes(s)).ToArray();
    static byte[] Latin(string s) => new byte[] { 0 }.Concat(Encoding.Latin1.GetBytes(s)).ToArray();

    static Dictionary<string, byte[]> Unpack(string path, MusicFolder.Track t)
    {
        var all = File.ReadAllBytes(path);
        var files = new Dictionary<string, byte[]>();
        long at = 0;
        foreach (var f in t.Files)
        {
            files.Add(f.Name, all.Skip((int)at).Take((int)f.Size).ToArray());
            at += (f.Size + 2047) / 2048 * 2048;
        }
        if (at != all.Length)
            throw new Exception("the track's length");
        return files;
    }

    /* The menu disc with the songs' track, read as the console does: from the volume descriptor at sector 45016 through the directories, each
     * sector from the track that has it. */
    static void Discs(string root, string track, MusicFolder.Track songs, Action<bool, string> check)
    {
        var data = Path.Combine(root, "disc_data");
        Directory.CreateDirectory(Path.Combine(data, "FONT"));
        var ip = new byte[0x8000];
        Encoding.ASCII.GetBytes("1ST_READ.BIN    ").CopyTo(ip, 0x60);
        File.WriteAllBytes(Path.Combine(root, "IP.BIN"), ip);
        File.WriteAllBytes(Path.Combine(data, "1ST_READ.BIN"), Enumerable.Range(0, 100000).Select(i => (byte)(i * 7)).ToArray());
        File.WriteAllText(Path.Combine(data, "EMPTY.TXT"), "");
        File.WriteAllText(Path.Combine(data, "OPENMENU.INI"), "[OPENMENU]");
        File.WriteAllBytes(Path.Combine(data, "FONT", "A.FNT"), new byte[5000].Select(_ => (byte)9).ToArray());
        foreach (bool kept in new[] { false, true })
        {
            var dir = Path.Combine(root, "gdi" + kept);
            Directory.CreateDirectory(dir);
            File.WriteAllBytes(Path.Combine(dir, "track04.raw"), new byte[2352]);
            File.WriteAllText(Path.Combine(dir, "disc.gdi"), "5\n1 0 4 2048 track01.iso 0\n2 450 0 2352 track02.raw 0\n3 45000 4 2048 track03.iso 0\n4 0 0 2352 track04.raw 0\n5 0 4 2048 track05.iso 0\n");
            var b = new DiscUtils.Gdrom.GDromBuilder { TruncateData = true, VolumeIdentifier = "OPENMENU", Music = songs, MusicTrackName = "track05.iso" };
            if (!kept)
                File.Copy(track, Path.Combine(dir, "track05.iso")); // else the disc is made while the file is still in the old menu's folder
            b.UpdateGdiFile(b.BuildGDROM(data, Path.Combine(root, "IP.BIN"), new List<string> { Path.Combine(dir, "track04.raw") }, dir), Path.Combine(dir, "disc.gdi"));
            check(File.Exists(Path.Combine(dir, "track05.iso")) == !kept, "the songs' track is not written by the disc's builder");
            if (kept)
                File.Copy(track, Path.Combine(dir, "track05.iso"));

            var gdi = File.ReadAllLines(Path.Combine(dir, "disc.gdi")).Where(l => l.Length > 0).ToList();
            var tracks = gdi.Skip(1).Select(l => l.Split(' ')).Skip(2).Select(l => (Lba: long.Parse(l[1]), Type: l[2], Size: int.Parse(l[3]), File: l[4])).ToList();
            check(gdi[0] == "7" && string.Join(" ", tracks.Select(t => t.Type)) == "4 0 4 0 4", "data and sound take turns: " + string.Join(" ", tracks.Select(t => t.Type)));
            bool apart = true;
            for (int i = 0; i < tracks.Count; i++)
            {
                long end = tracks[i].Lba + new FileInfo(Path.Combine(dir, tracks[i].File)).Length / tracks[i].Size;
                apart &= i + 1 < tracks.Count ? end + 150 <= tracks[i + 1].Lba : end == 549150;
            }
            check(apart, "150 sectors between the tracks, the last one ends the disc");
            byte[] Read(uint lba, uint n)
            {
                var t = tracks.Last(x => x.Lba <= lba);
                using (var f = File.OpenRead(Path.Combine(dir, t.File)))
                {
                    var got = new byte[n];
                    f.Position = (lba - t.Lba) * 2048;
                    if (t.Type != "4" || f.Read(got, 0, got.Length) != got.Length)
                        throw new Exception($"sector {lba} is not on the disc");
                    return got;
                }
            }
            var found = new Dictionary<string, byte[]>();
            void Walk(uint lba, uint n, string path)
            {
                var d = Read(lba, n);
                for (int at = 0; at < d.Length;)
                {
                    if (d[at] == 0) { at = (at / 2048 + 1) * 2048; continue; }
                    var name = Encoding.ASCII.GetString(d, at + 33, d[at + 32]);
                    uint where = BitConverter.ToUInt32(d, at + 2), size = BitConverter.ToUInt32(d, at + 10);
                    if (name[0] > 1)
                    {
                        if ((d[at + 25] & 2) != 0) Walk(where, size, path + name + "/");
                        else found[path + name.Split(';')[0]] = size == 0 ? new byte[0] : Read(where, size);
                    }
                    at += d[at];
                }
            }
            var pvd = Read(45016, 2048);
            Walk(BitConverter.ToUInt32(pvd, 158), BitConverter.ToUInt32(pvd, 166), "");
            var inTrack = Unpack(track, songs);
            check(inTrack.All(f => found.TryGetValue("MUSIC/" + f.Key, out var x) && x.SequenceEqual(f.Value)), "every song is found on the disc");
            check(Directory.GetFiles(data, "*", SearchOption.AllDirectories).All(f => found.TryGetValue(Path.GetRelativePath(data, f).Replace('\\', '/'), out var x) && x.SequenceEqual(File.ReadAllBytes(f)))
                && found.Count == inTrack.Count + 4, "and every file of the menu");
        }
    }

    public static void Run(Action<bool, string> check)
    {
        var root = Path.Combine(Path.GetTempPath(), "musictest_" + Guid.NewGuid().ToString("N"));
        var music = Path.Combine(root, "Music");
        var data = Path.Combine(root, "data");
        Directory.CreateDirectory(Path.Combine(music, "Driving", "Night"));
        Directory.CreateDirectory(data);
        try
        {
            check(MusicFolder.Find(root) == music, "the folder in any case");
            var track = Path.Combine(root, "track05.iso");
            check(MusicFolder.Write(music, track, 0) == null && !File.Exists(track) && MusicFolder.Key(music) == null && MusicFolder.Key(null) == null, "no songs: nothing written");

            var cover = new byte[100000];
            for (int i = 0; i < cover.Length; i++)
                cover[i] = (byte)(i % 4 == 0 ? 0xFF : i % 4 == 1 ? 0xFB : 0x90); // looks like frames
            File.WriteAllBytes(Path.Combine(music, "b.mp3"), Id3(("TIT2", Utf16("Caf\u00e9 \u2013 Na\u00efve")), ("APIC", cover), ("TPE1", Latin("Bj\u00f6rk"))).Concat(Frames(100, 1)).ToArray());
            var v1 = new byte[128];
            Encoding.ASCII.GetBytes("TAGOld Title").CopyTo(v1, 0);
            Encoding.ASCII.GetBytes("Old Artist").CopyTo(v1, 33);
            File.WriteAllBytes(Path.Combine(music, "a.MP3"), Frames(200, 2).Concat(v1).ToArray());
            File.WriteAllBytes(Path.Combine(music, "._a.mp3"), new byte[4096]);
            File.WriteAllBytes(Path.Combine(music, "not music.mp3"), new byte[300000]);
            File.WriteAllBytes(Path.Combine(music, "Driving", "01 - Some One - Zulu.mp3"), Frames(50, 3));
            File.WriteAllBytes(Path.Combine(music, "Driving", "02 - Alpha.mp3"), Frames(50, 1).Concat(Frames(50, 1)).ToArray()); // the same sound as b.mp3
            File.WriteAllBytes(Path.Combine(music, "Driving", "Night", "x.mp3"), Id3(("TIT2", Latin("Second")), ("TRCK", Latin("2/9"))).Concat(Frames(40, 5)).ToArray());
            File.WriteAllBytes(Path.Combine(music, "Driving", "Night", "y.mp3"), Id3(("TIT2", Latin("First")), ("TRCK", Latin("1"))).Concat(Frames(40, 6)).ToArray());

            var r = MusicFolder.Scan(music);
            var t = MusicFolder.Write(music, track, 0);
            var inTrack = Unpack(track, t);
            var lines = Encoding.ASCII.GetString(inTrack["MUSIC.LST"]).TrimEnd('\n').Split('\n').Skip(1).Select(l => l.Split('\t')).ToList();
            check(r.Skipped.SequenceEqual(new[] { "not music.mp3" }), "a file that is not music is left out: " + string.Join(", ", r.Skipped));
            check(string.Join("|", lines.Select(l => l[4])) == "Old Title|Cafe - Naive|Zulu|Alpha|First|Second", "titles and order: " + string.Join("|", lines.Select(l => l[4])));
            check(string.Join("|", lines.Select(l => l[2])) == "||Driving|Driving|Driving - Night|Driving - Night", "folders");
            check(string.Join("|", lines.Select(l => l[3])) == "Old Artist|Bjork|Some One|||", "artists");
            check(lines[0][1] == "5" && lines[1][1] == "3", "seconds");
            check(lines[1][0] == lines[3][0] && inTrack.Count == 7, "the same song twice is one file");
            check(inTrack[lines[0][0]].SequenceEqual(Frames(200, 2)) && inTrack[lines[1][0]].SequenceEqual(Frames(100, 1)),
                "only the sound is on the disc");
            check(lines.All(l => l[0].Length == 12 && l[0].EndsWith(".MP3") && l.Length == 5), "names for the disc");
            check(MusicFolder.Size(music) > 100000 && MusicFolder.Size(null) == 0, "size");

            // the track is known again as long as the folder is the same
            var key = MusicFolder.Key(music);
            var again = MusicFolder.Open(track, key);
            check(again != null && again.Bytes == t.Bytes && again.Files.SequenceEqual(t.Files), "the track is read back");
            check(MusicFolder.Open(track, new string('0', 64)) == null && MusicFolder.Open(track + "x", key) == null && MusicFolder.Open(track, null) == null, "another folder's track is not taken");
            Discs(root, track, t, check);
            var whole = File.ReadAllBytes(track);
            File.WriteAllBytes(track, whole.Take(whole.Length - 2048).ToArray());
            check(MusicFolder.Open(track, key) == null, "a cut file is not taken");
            File.WriteAllBytes(track, new byte[2048].Concat(whole.Skip(2048)).ToArray());
            check(MusicFolder.Open(track, key) == null, "a file whose index was not written is not taken");
            File.SetLastWriteTimeUtc(Path.Combine(music, "b.mp3"), new DateTime(2020, 1, 1, 0, 0, 0, DateTimeKind.Utc));
            check(MusicFolder.Key(music) != key, "an edited song changes the key");
            key = MusicFolder.Key(music);
            File.Move(Path.Combine(music, "Driving", "Night", "y.mp3"), Path.Combine(music, "Driving", "Night", "z.mp3"));
            check(MusicFolder.Key(music) != key, "a renamed song changes the key");
            key = MusicFolder.Key(music);
            File.WriteAllText(Path.Combine(music, "cover.jpg"), "x");
            check(MusicFolder.Key(music) == key, "other files do not");

            bool threw = false;
            try { MusicFolder.Write(music, track, MusicFolder.MaxDiscBytes - 1000); }
            catch (InvalidDataException e) { threw = e.Message.Contains("room"); }
            check(threw, "too much for the disc");
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }
}
