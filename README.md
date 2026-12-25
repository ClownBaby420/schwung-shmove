# SHMOVE

A [Schwung](https://github.com/charlesvestal/schwung) tool for Ableton Move. Play a pad, and it is written to the next step of Move's own sequencer. You don't press the step button; SHMOVE does.

![SHMOVE's screen](docs/screen.png)

The notes land in Move's normal clip, on the track you have selected, with Move's own sounds. There is nothing to export, and everything else on Move keeps working while SHMOVE is open.

## Install

In Schwung Manager (`http://move.local:7700`), choose **Install Custom Module → From GitHub URL** and paste this repository's address. Then open SHMOVE from Schwung's Tools menu, with Move stopped.

Needs Schwung 1.9.4 or newer.

## Controls

| Do this | What happens |
| --- | --- |
| Play a pad | The note goes on the next step |
| Play pads together | They go on one step as a chord. Fast notes that overlap stay separate steps (drums: see below) |
| Right | Skips a step |
| Right while holding pads | Makes the note longer, one step for each press |
| Loop (tap) | Ends the loop where the little guy stands and stops writing, so you can jam; tap again to go on |
| Left | Goes one step back; the next pad replaces what is there (drums: is added) |
| Tap a step | Removes it, as always on Move; the next pad goes there |
| Delete | Clears the clip as usual, and SHMOVE starts at step 1 again |
| Track buttons | Switch tracks; each track goes on where you left it |
| Hold Shift | Shows Move's own screen |
| Back | Turns SHMOVE off |

After the 16 steps on the buttons SHMOVE goes on: it turns to the next page as soon as one is full, and with your next note Move adds a bar to the clip. That goes on up to 256 steps (all 16 bars a clip can have, with sixteenths). It follows Move's step grid (Shift + step 3), so with 1/32 each pad fills the next 32nd, and triplets work too. Shift + Left/Right goes a page back or on.

**The step button you are on goes round the colours of the rainbow**, so you can see where you are without counting. The others keep Move's own colours. While you jam, all of them are Move's.

![SHMOVE's screen while you jam](docs/jam.png)

**Tap Loop** when you have what you want: the loop ends right where the little guy stands, at any number of steps, and the pads only play. Notes after the end aren't lost, they are just outside the loop. Listen to it, jam over it, record that with Move's own Record button. The arrows still move the little guy one step at a time; tap Loop again and writing goes on where he stands. Holding Loop is Move's own: with the wheel it makes the loop longer or shorter.

## Drum tracks

On a drum track, one press of a step button only writes or removes the drum you hit last. That is how Move works, and SHMOVE uses Move's own step buttons. So:

- **Two or more drums at once** go on the same step. Move takes the one you hit last right away. SHMOVE then selects each of the others with Shift + pad, which makes no sound on Move, and presses the step again. It does that in the first gap after you let go of the pads.
- **Tapping a step** removes the drum you hit last from it. If that drum isn't on the step, it is added.

## Good to know

- **256 steps**, on tracks 1 to 4. Holding pads and pressing Right stops a note at the end of its page (the 16 step buttons). For a longer one, close SHMOVE and do it on Move: hold the step and turn the wheel. To leave a whole bar empty, make the clip longer on Move first.
- **Opening.** Tracks without a clip get an empty one when SHMOVE opens, so that Move doesn't start playing at your first note. This takes up to about 2 seconds, or longer in a new set if Move is slow to respond.
- **Longer notes.** Move only makes a note longer if its step is held for a moment. SHMOVE does that as soon as you pause for a quarter of a second, so the note gets its length a little later than you play it.
- **Older steps.** SHMOVE sees steps that were there before you opened it by Move's step lights. Playing over one replaces it. On a drum track the drum is added, and stays if it was there already. If you play faster than Move can light a new page, the first notes on that page can miss.
- **Timing.** Notes land exactly on the step.
- **Screen reader.** With Schwung's screen reader on, SHMOVE says which track and step you are on after a track change or an arrow. It doesn't talk over the notes you play.

## What it uses of Schwung

- To light a step button, SHMOVE reads what Schwung keeps of Move's lights for its web mirror, so that it can put Move's own colour back. Where that isn't there, there is no light, and everything else works.
- What is in your clips, and which page of steps Move shows, come from Schwung's `move_model_on` diagnostics. SHMOVE switches them on while it is open and removes that file and its logs afterwards. If they were there before, it leaves them alone. `host_get_move_info()` tells about clips too since Schwung 1.12, but not the page, so it only stands in when the diagnostics don't answer.
- While it is open, SHMOVE changes the live Keep Schwung and Shadow UI Trigger settings, and puts them back when it closes.

## Build it yourself

You need Node, Python and Schwung's sources.

```sh
pip install ziglang==0.13.0
git clone --depth 1 --branch v1.11.0 https://github.com/charlesvestal/schwung ../schwung
./build.sh ../schwung/src/
```

`build.sh` compiles the module for Move, runs the tests against a simulated Move and packs `shmove-module.tar.gz`.

To release, set `version` in `shmove/module.json` and publish a GitHub release with the same number as its tag, such as `v1.0.0`. GitHub builds, tests and attaches the package, and updates `release.json`.

## Credits

Idea, design and testing on the Move by clownbaby. The code was written with an AI coding tool, Claude Code by Anthropic.

MIT license. The headers in `src/host/` are from Schwung, © Charles Vestal, also MIT (see `src/host/LICENSE-schwung`).
