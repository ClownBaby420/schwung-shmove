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
| Play pads together | They go on one step as a chord |
| Right | Skips a step |
| Right while holding pads | Makes the note longer |
| Left | Goes one step back; the next pad replaces what is there |
| Tap a step | Removes it, as always on Move; the next pad goes there |
| Delete | Clears the clip as usual, and SHMOVE starts at step 1 again |
| Track buttons | Switch tracks; each track goes on where you left it |
| Hold Shift | Shows Move's own screen |
| Back | Turns SHMOVE off |

When all 16 steps are full, the pads still play but no more steps are written. So you can jam over your loop, and record that with Move's own Record button.

## Good to know

- **One page.** SHMOVE writes the first 16 steps, on tracks 1 to 4.
- **Opening.** Tracks without a clip get an empty one when SHMOVE opens, so that Move doesn't start playing at your first note. This takes up to about 1.5 seconds.
- **Older steps.** SHMOVE can't see steps that were there before you opened it. Playing over one of them turns it off.
- **Timing.** Notes land exactly on the step.
- **Screen reader.** With Schwung's screen reader on, SHMOVE says which track and step you are on after a track change or an arrow. It doesn't talk over the notes you play.

## Build it yourself

You need Node, Python and Schwung's sources.

```sh
pip install ziglang==0.13.0
git clone --depth 1 --branch v1.11.0 https://github.com/charlesvestal/schwung ../schwung
./build.sh ../schwung/src/
```

`build.sh` compiles the module for Move, runs the tests against a simulated Move and packs `shmove-module.tar.gz`.

To release, set `version` in `shmove/module.json` and publish a GitHub release with the same number as its tag, such as `v0.11.1`. GitHub builds, tests and attaches the package, and updates `release.json`.

## Credits

Idea, design and testing on the Move by clownbaby. The code was written with an AI coding tool, Claude Code by Anthropic.

MIT license. The headers in `src/host/` are from Schwung, © Charles Vestal, also MIT (see `src/host/LICENSE-schwung`).
