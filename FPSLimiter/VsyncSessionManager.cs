using Playnite.SDK;
using Playnite.SDK.Models;
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;

namespace FPSLimiter
{
    /// <summary>
    /// Per-game override of AMD's driver-level "Wait for Vertical Refresh" (VSync) setting, via the
    /// same ADLX companion (FreeSyncControl.exe) used for FreeSync. Modes match ADLX:
    /// 0 = Always off, 1 = Off unless app specifies, 2 = On unless app specifies, 3 = Always on.
    /// The driver setting is per GPU, so the original mode is remembered, written to a restore file
    /// (survives a crash), and put back when the last overriding game stops.
    /// </summary>
    internal sealed class VsyncSessionManager
    {
        public const int NoOverride = -1;
        private static readonly ILogger logger = LogManager.GetLogger();
        private readonly object gate = new object();
        private readonly Dictionary<Guid, int> requests = new Dictionary<Guid, int>();
        private int? originalMode;
        private static string HelperPath => Path.Combine(Path.GetDirectoryName(typeof(VsyncSessionManager).Assembly.Location), "FreeSyncControl.exe");

        public string StateFile { get; set; }
        public bool Available => File.Exists(HelperPath) && ReadMode().HasValue;
        public int? GetCurrentMode() => ReadMode();

        private int? ReadMode()
        {
            string output;
            if (!Run("vsync-state", out output)) return null;
            int mode;
            return int.TryParse(output.Trim(), out mode) && mode >= 0 && mode <= 3 ? (int?)mode : null;
        }

        private bool WriteMode(int mode)
        {
            string output;
            // Re-read is the source of truth, not the helper's exit code.
            Run("vsync-set " + mode, out output);
            return ReadMode() == mode;
        }

        private static bool Run(string arguments, out string output)
        {
            output = null;
            if (!File.Exists(HelperPath)) return false;
            try
            {
                using (var process = new Process())
                {
                    process.StartInfo = new ProcessStartInfo(HelperPath, arguments)
                    {
                        UseShellExecute = false,
                        CreateNoWindow = true,
                        RedirectStandardOutput = true,
                        RedirectStandardError = true,
                        WorkingDirectory = Path.GetDirectoryName(HelperPath)
                    };
                    if (!process.Start()) return false;
                    if (!process.WaitForExit(4000))
                    {
                        try { process.Kill(); } catch { }
                        logger.Warn("VSync companion timed out; no state can be confirmed.");
                        return false;
                    }
                    output = process.StandardOutput.ReadToEnd().Trim();
                    if (process.ExitCode == 0) return true;
                    logger.Warn("VSync companion refused '" + arguments + "' (code " + process.ExitCode + ").");
                }
            }
            catch (Exception ex) { logger.Warn("VSync companion error: " + ex.Message); }
            return false;
        }

        private void PersistOriginal(int mode)
        {
            try
            {
                if (string.IsNullOrEmpty(StateFile)) return;
                Directory.CreateDirectory(Path.GetDirectoryName(StateFile));
                File.WriteAllText(StateFile, mode.ToString());
            }
            catch (Exception ex) { logger.Warn("Could not persist VSync restore state: " + ex.Message); }
        }

        private void ClearPersisted()
        {
            try { if (!string.IsNullOrEmpty(StateFile) && File.Exists(StateFile)) File.Delete(StateFile); }
            catch (Exception ex) { logger.Warn("Could not clear VSync restore state: " + ex.Message); }
        }

        private bool TryRestore()
        {
            if (!originalMode.HasValue) return true;
            if (!WriteMode(originalMode.Value)) return false;
            originalMode = null;
            ClearPersisted();
            return true;
        }

        /// <summary>Startup recovery after a crash/kill that left the driver VSync mode overridden.</summary>
        public void RecoverPending()
        {
            lock (gate)
            {
                try
                {
                    if (string.IsNullOrEmpty(StateFile) || !File.Exists(StateFile) || requests.Count > 0) return;
                    int wanted;
                    if (!int.TryParse(File.ReadAllText(StateFile).Trim(), out wanted) || wanted < 0 || wanted > 3)
                    {
                        ClearPersisted();
                        return;
                    }
                    var current = ReadMode();
                    if (!current.HasValue) return; // helper unavailable: keep marker, retry next start
                    if (current.Value == wanted || WriteMode(wanted))
                    {
                        ClearPersisted();
                        logger.Info("AMD VSync mode restored after the previous session ended without restoring it.");
                    }
                    else logger.Warn("AMD VSync recovery failed. Restore it in AMD Software (Graphics > Wait for Vertical Refresh).");
                }
                catch (Exception ex) { logger.Warn("VSync recovery error: " + ex.Message); }
            }
        }

        /// <summary>desiredMode = NoOverride (-1) releases this game's override; 0..3 applies that mode.</summary>
        public void Update(Game game, int desiredMode)
        {
            if (game == null) return;
            lock (gate)
            {
                if (desiredMode < 0 || desiredMode > 3) { Release(game.Id); return; }
                var current = ReadMode();
                if (!current.HasValue) return; // unsupported / multi-GPU: never make speculative changes
                if (!originalMode.HasValue)
                {
                    originalMode = current.Value;
                    PersistOriginal(current.Value);
                }
                if (current.Value != desiredMode && !WriteMode(desiredMode))
                {
                    if (requests.Count == 0) { originalMode = null; ClearPersisted(); }
                    return;
                }
                requests[game.Id] = desiredMode;
                logger.Info("AMD VSync mode " + desiredMode + " applied for " + game.Name + ".");
            }
        }

        public void Stop(Guid gameId) { lock (gate) Release(gameId); }

        private void Release(Guid id)
        {
            requests.Remove(id);
            if (requests.Count > 0) return;
            if (!originalMode.HasValue) return;
            if (!TryRestore() && !TryRestore())
                logger.Warn("AMD VSync restoration failed. It will be retried; restore it in AMD Software if it stays changed.");
            else
                logger.Info("AMD VSync previous mode restored after game/session ended.");
        }

        public void RestoreAll()
        {
            lock (gate)
            {
                requests.Clear();
                if (originalMode.HasValue && !TryRestore() && !TryRestore())
                    logger.Warn("AMD VSync restoration on exit failed; it will be retried on the next start.");
            }
        }
    }
}
