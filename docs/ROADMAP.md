# Roadmap

What is in `0.1.0` is a *skin*: it draws over the vanilla main menu. The steps
below turn it into a UI that replaces rather than decorates. Each one is gated on
something measurable, not on a date.

## 0.1 — menu skin (done)

* three verified hooks, two draw calls per frame, RGB title/buttons/stripe/badge,
* refusal to hook an unverified build,
* 68 tests, including the bundle run against a simulated Frida runtime.

## 0.2 — first device run

The blocker for everything else: no screenshot from hardware exists yet.

* run on a real arm64 device, capture the badge and the skin,
* record the learned route string and put it in `detect.menuRoutes`,
* measure the delta between the panel rects and the vanilla buttons at 1080p,
  1440p and with GUI scale 1–4, and store the corrections in `menu.buttons.*`,
* add the screenshot and the measurements to this repository.

Exit criterion: two devices, three resolutions, panels within ~4 px of the vanilla
widgets.

## 0.3 — tap feedback and hover

* map the button fill slot (see [SLOT_MAPPING.md](SLOT_MAPPING.md)) so panels can
  be positioned from the game's own rectangles instead of fractions,
* hook the touch path to brighten the panel under the finger — still drawing only,
  input keeps going to the game,
* add an "active" state to `rgb.js` (a pulse that decays).

## 0.4 — real widgets

* draw text with the game's own font through `MinecraftUIRenderContext` so labels
  match the game's typography instead of an 8x8 bitmap,
* add a settings card drawn by CaramelUI that reads/writes through the existing
  vanilla screen's controls (no new state),
* keep the overlay as a fallback for any screen where a slot has not been mapped.

## 0.5 — routes

* register an OreUI route of our own (`OreUI::View::OnReadyForBindings` plus the
  route table) and ship the HTML/JS as a resource pack the client loads,
* feature-detect on the route table signature so a new Bedrock version degrades to
  the overlay instead of breaking.

## Not planned

* anything that patches `libminecraftpe.so` on disk,
* bypassing purchases, marketplace content or account checks,
* shipping Mojang assets in this repository.

## How to contribute a step

1. add `offsets/mcpe-<version>.json` with `tools/make_profile.py` (the bundle picks
   it up by library size; `tools/verify_offsets.py` then checks it),
2. implement it behind a config flag in `payload/config.json`,
3. add tests, including a signature test for every new hook,
4. `npm test && node tools/build.js --check`,
5. open a PR with a screenshot or a log excerpt from a device.
