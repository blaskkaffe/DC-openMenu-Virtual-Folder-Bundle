/* The menu's folder on the card is replaced: also with the songs' track moved from the old folder, and after an interruption at every step. */
using System;
using System.IO;
using System.Linq;
using GDMENUCardManager.Core;

static class SaveTests
{
    const string Keep = "track05.iso";

    static void Put(string folder, params string[] files)
    {
        Directory.CreateDirectory(folder);
        foreach (var f in files)
            File.WriteAllText(Path.Combine(folder, f.Split('=')[0]), f.Split('=')[1]);
    }

    static string Files(string folder) => string.Join(" ", Directory.GetFiles(folder).Select(f => Path.GetFileName(f) + "=" + File.ReadAllText(f)).OrderBy(x => x, StringComparer.Ordinal));

    static bool Throws(Action a)
    {
        try { a(); return false; }
        catch (IOException) { return true; }
    }

    public static void Run(Action<bool, string> check)
    {
        var top = Path.Combine(Path.GetTempPath(), "savetest_" + Guid.NewGuid().ToString("N"));
        int n = 0;
        (string root, CardSaveTransaction save) Start()
        {
            var root = Path.Combine(top, (++n).ToString());
            Put(Path.Combine(root, "01"), "disc.gdi=old", "track07.iso=old", Keep + "=songs");
            var t = CardSaveTransaction.Begin(root, Array.Empty<CardSaveTransaction.Move>(), null);
            t.Renumber();
            Put(t.BeginMenu(true), "disc.gdi=new", "track07.iso=new");
            return (root, t);
        }
        const string done = "disc.gdi=new track05.iso=songs track07.iso=new";
        bool Clean(string root) => Directory.GetFileSystemEntries(root).Length == 1 && Files(Path.Combine(root, "01")) == done;
        try
        {
            var (root, save) = Start();
            save.PublishMenu(keep: Keep);
            check(Files(Path.Combine(root, "01")) == done, "the songs' track goes from the old menu into the new one: " + Files(Path.Combine(root, "01")));
            Put(save.BeginMenu(true), "disc.gdi=new", "track07.iso=new"); // the menu is made twice in some saves
            save.PublishMenu(keep: Keep);
            save.CommitDatabase(null);
            save.Complete();
            check(Clean(root), "nothing is left beside it");

            (root, save) = Start();
            save.PublishMenu();
            check(Files(Path.Combine(root, "01")) == "disc.gdi=new track07.iso=new", "without it the old folder goes as a whole");

            // the program or the card is gone after each step: the next start finishes the save
            for (int step = 0; step <= 5; step++)
            {
                (root, save) = Start();
                var staging = Path.Combine(root, CardSaveTransaction.DirectoryName);
                var journal = Path.Combine(root, CardSaveTransaction.JournalFileName);
                check(Throws(() => save.PublishMenu(replacementPublished: _ => throw new IOException("pulled out"), keep: Keep)), "interrupted");
                string final = Path.Combine(root, "01"), backup = Directory.GetDirectories(staging, "backup-*").Single();
                string stage = Path.Combine(staging, System.Text.Json.JsonDocument.Parse(File.ReadAllText(journal)).RootElement.GetProperty("Menu").GetProperty("Stage").GetString());
                check(File.ReadAllText(journal).Contains("\"Version\":2"), "an older program does not touch this save");
                if (step < 4) // back to before the last steps
                    File.WriteAllText(journal, File.ReadAllText(journal).Replace("\"Cleanup\"", "\"Publishing\""));
                if (step < 3)
                    Directory.Move(final, stage);
                if (step < 2)
                    File.Move(Path.Combine(stage, Keep), Path.Combine(backup, Keep));
                if (step < 1)
                    Directory.Move(backup, final);
                if (step == 5) // while the old folder was being deleted
                    File.Delete(Path.Combine(backup, "disc.gdi"));
                CardSaveTransaction.Recover(root);
                check(Clean(root), $"finished after an interruption at step {step}: {Files(final)}");
            }

            // the songs are nowhere: the old menu's folder is not deleted
            (root, save) = Start();
            Throws(() => save.PublishMenu(replacementPublished: _ => throw new IOException(), keep: Keep));
            File.Delete(Path.Combine(root, "01", Keep));
            check(Throws(() => CardSaveTransaction.Recover(root)) && Directory.GetDirectories(Path.Combine(root, CardSaveTransaction.DirectoryName), "backup-*").Length == 1, "without the songs nothing is deleted");

            (root, save) = Start();
            check(Throws(() => save.PublishMenu(keep: "..\\x.iso")) && Throws(() => save.PublishMenu(keep: "track09.iso")) && File.ReadAllText(Path.Combine(root, "01", "disc.gdi")) == "old",
                "only a track that is there can be kept");
        }
        finally
        {
            Directory.Delete(top, true);
        }
    }
}
