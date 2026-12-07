# Death Stranding 2 (PPSA02015) save hang on a jailbroken PS5: cause and fix

On a jailbroken PS5, choosing **Manual Save → New Save Data** in Death Stranding 2 leaves the saving animation
spinning forever. The game itself keeps running. Quick saves and checkpoint saves appear to work.

**Cause:** the game's `fakelib` folder ships a backported `libSceSaveData.native.sprx` that doesn't work on the
console's firmware. **Fix:** have ShadowMount+ load the game's other backported libraries from a `fakelib2` folder
without that one, so the game uses the console's own save library.

Tested on firmware 13.42 with kstuff, ShadowMount+ v1.7beta12, and Death Stranding 2 installed as an **fpkg**
(CheatRunner identifies the build as 01.013.000). After the fix, New Save Data creates a new slot and the save
page lists every slot.

## Fix, step by step

You need:

- ShadowMount+ **newer than 1.6 beta 16**. It mounts `/data/homebrew/backports/<TITLE>/fakelib2` in place of the
  game's own `fakelib` when that folder exists.
- FTP access to the console (ftpsrv on port 2121 is assumed below).
- `fakelib2` must come from **the same game version** you're running. Rebuild it after a game update.

### Option A: the script (fpkg and exFAT installs)

1. Get `make_fself.py` from [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk), at
   `samples/install_app/make_fself.py`.
2. Start Death Stranding 2 on the console. The title screen is enough.
3. Run this on your computer:

   ```bash
   MAKE_FSELF=/path/to/make_fself.py ./make-fakelib2.sh <ps5-ip>
   ```

   It copies the running game's `app0/fakelib`, leaves out `libSceSaveData.native.sprx`, wraps any plain ELF
   libraries as fake-signed SELFs (see "fpkg vs exFAT" below), uploads the rest to
   `/data/homebrew/backports/PPSA02015/fakelib2/`, and reads each file back to confirm the upload.
4. Close the game and start it again.

### Option B: by hand

1. Start the game. Its `fakelib` is visible over FTP only while it runs, at
   `/mnt/sandbox/PPSA02015_<NNN>/app0/fakelib/`. For this build it holds four files: `libSceAgc.sprx`,
   `libSceAgcDriver.sprx`, `libScePsml.sprx` and `libSceSaveData.native.sprx`.
2. Copy `libSceAgc.sprx`, `libSceAgcDriver.sprx` and `libScePsml.sprx` to your computer. **Do not copy
   `libSceSaveData.native.sprx`.**
3. **fpkg installs:** wrap each file as a fake-signed SELF:

   ```bash
   python3 make_fself.py libSceAgc.sprx out/libSceAgc.sprx
   ```

   Check the first four bytes. A plain ELF starts with `7f 45 4c 46`, a SELF with `4f 15 3d 1d`. Files that are
   already SELFs (exFAT dumps) can be used as they are.
4. Create `/data/homebrew/backports/PPSA02015/fakelib2/` on the console and upload the three files into it.
5. Close the game and start it again.

### Check that it worked

- `/data/shadowmount/debug.log` shows `[FAKELIB] fakelib2 mounted for PPSA02015`.
- The console's kernel log (klog) no longer shows `0x809f8007(api_id=6)` after a launch or a save.
- Manual Save → New Save Data finishes and a new `sdimg_MANUALSAVE<n>` appears in
  `/user/home/<user>/savedata_prospero/PPSA02015/`.

**To undo:** delete `/data/homebrew/backports/PPSA02015/fakelib2`.

## fpkg vs exFAT installs

This is the part that breaks the fix on fpkg installs if you follow instructions written for exFAT dumps.

- **exFAT image installs:** the libraries in `fakelib` are SELF files. Copy them as they are.
- **fpkg installs:** the package stores `fakelib` as **plain ELF** files. The console loads those only from inside
  the game's own package. Copied to `/data`, they stop the game from launching, and the kernel log shows:

  ```
  ERROR: sceSblAuthMgrAuthHeader(324) sceSblAuthMgrAuthHeader:readHeader -37
  [rtld] ERROR self_load_shared_object:2758: B: error 46 (libSceAgcDriver.sprx)
  ```

  Wrap them with `make_fself.py` (default settings) first. That's what fixed the game here.

**ftpsrv decrypts SELFs on download.** ftpsrv (v0.22 here) returns `.sprx`/`.self` files decrypted to plain ELF on
download, and `LIST`/`SIZE` report the decrypted size. That makes a SELF look like a plain ELF, and a fresh upload
look as if it never landed. Send the `SELF` command first to get the raw bytes: `curl -Q "SELF" ftp://...`.

## What was found

The console's kernel log (klog, port 3232 with a klog server) showed `libSceSaveData` failing in one place only:

```
[libSceSaveData] api_id: 6, userId=<user>, titleId=, dirName=MANUALSAVE1
[libSceSaveData] GetResult : ExecResult : 0x809f8007(api_id=6) ...
```

- `api_id 6` is `sceSaveDataDirNameSearch`, the save-slot listing. With the backported library it failed **every**
  time: at launch, after quick and checkpoint saves, and after manual saves. Other games on the same console
  didn't fail.
- The save itself was written each time: the slot and `PROFILE` were mounted, updated and unmounted without
  errors. Only the listing afterwards failed. The Save page waits for that listing, so its spinner never stops.
  Quick and checkpoint saves get the same failure but show no spinner.
- With the console's own library (the fix), the same calls succeed and the page lists every slot.

Ruled out along the way:

- **Cheats:** the save hangs with cheats off.
- **Rest mode:** it happens after a fresh boot.
- **Damaged saves:** restoring older saves doesn't help.
- **PSN:** the game's network threads are idle while it hangs.
- **"Free up at least 0 KB":** this message came from a different problem, the save library's heap running out
  of memory (`0x809f8003`) in a long session with cheats on. Toggling cheats off doesn't free it. Restart the game.

### `libSceSaveData` api_id numbers

Each library function logs its number. These were matched by reading each function's code in the running game:

| api_id | function | api_id | function |
|---|---|---|---|
| 3 | GetMountInfo | 63 | Terminate |
| 4 | Delete | 90 | Mount3 |
| 6 | DirNameSearch | 91 | Commit |
| 9 | SetParam | 92 | Umount2 |
| 10 | GetParam | 94 | SaveIcon |
| 41 | Backup | 95 | LoadIcon |
| 42 | SyncSaveDataMemory | 98 | TransferringMount |
| 43 | GetEventResult | 101 | Prepare |

Error codes seen:

- `0x809f8007`: DirNameSearch with the backported library. This is the bug.
- `0x809f8022`: mounting a save directory that doesn't exist. This is normal: the game probes for a `CONFIG` save
  at launch and for free slots.
- `0x809f8003`: the save library's heap is out of memory.

### A warning for anyone debugging games on 13.42

Putting an `int3` breakpoint into the game's code made **every** save hang, even after the original byte was put
back, until the game was restarted. The breakpoint was written by making the code page writable and writing
through the kernel. Don't patch game code to trace save calls. The read-only tools below are safe.

## Tools

`tools/` holds the payloads used for the diagnosis. Build them with
[ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) (`make -C tools`) and send them to the ELF loader
(port 9021) while the game runs. Each writes `[tag]` lines to the klog and a report in `/data`.

- `ds2-threads.c`: samples every game thread three times, a second apart: its name, registers and the game-code
  addresses on its stack. It attaches with ptrace for a few milliseconds per sample.
- `ds2-saveapi.c`: maps `api_id` numbers to `sceSaveData*` functions by reading each function's code
  (read-only). This produced the table above.
- `ds2-state.c`: logs the game's process state: stopped or traced, and pending signals.

## Not included

The `.sprx` libraries themselves. They're Sony's copyrighted files. Build `fakelib2` from your own copy of the
game with the steps above.

Credit for the `fakelib2` override goes to the ShadowMount+ developers and to the community post that suggested
removing `libSceSaveData.native.sprx`. This repo adds the cause, the fpkg handling and the script.

## License

MIT, see [LICENSE](LICENSE). This covers the script and tools in this repo, not any Sony files.
