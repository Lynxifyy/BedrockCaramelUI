# Mapping more UI slots

CaramelUI only uses two named slots. Everything else in the pack is
`Class::vfunc_N`, and guessing which index draws a button is how a mod breaks on
the next update. This page is the harness that turns guesses into facts, run on a
device.

## 1. Find the draw call that paints a button

`MinecraftUIRenderContext` has 42 virtual slots and every screen is handed one.
Hook all of them, log the ABI shape and the first arguments, and compare counts
between two frames of the same screen — the slot that runs about once per visible
widget is the one you want.

```js
// frida -U -f com.mojang.minecraftpe -l probe.js
// any profile works; use the one whose game.versionLabel matches your build
const offsets = <paste offsets/mcpe-26.60.4.json or offsets/mcpe-26.33.json here>;
const base = Process.findModuleByName('libminecraftpe.so').base;
const ctx = offsets.classes.MinecraftUIRenderContext;
const counts = {};

for (const slot of ctx.slots) {
  const address = base.add(parseInt(slot.address, 16));
  Interceptor.attach(address, {
    onEnter(args) {
      const key = 'slot ' + slot.slot + ' (' + slot.args + ')';
      counts[key] = (counts[key] || 0) + 1;
      if (counts[key] === 1) {
        // first hit for this slot: dump the first six words of every argument
        const dump = [];
        for (let i = 0; i < 6; i++) {
          try {
            dump.push(args[i].toString() + ' -> ' + args[i].readPointer());
          } catch (e) {
            dump.push(args[i].toString());
          }
        }
        console.log(key + ' first args: ' + dump.join(' | '));
      }
    },
  });
}

setInterval(() => {
  const rows = Object.entries(counts).sort((a, b) => b[1] - a[1]);
  console.log(rows.slice(0, 15).map(([k, v]) => v + '  ' + k).join('\n'));
}, 5000);
```

Read the output like this:

* A slot that fires ~250x per 5 s while the menu sits still is a per-frame or
  per-widget call. High count + a pointer argument to a rectangle is a fill.
* A slot that fires 4x per frame on the title screen and 0x in game is a
  main-menu widget path.
* A slot whose first argument is a small struct with an `x, y, w, h`-looking
  quadruple is the rectangle fill; log 32 bytes at `args[1]` and look for four
  floats.

## 2. Confirm before you depend on it

Hooking a slot and drawing a marker where you think the rectangle is, is the only
proof that matters:

```js
const address = base.add(0x…);           // candidate fill slot
Interceptor.attach(address, {
  onEnter(args) {
    // log the rect you think it is, then compare with the screen by eye
    console.log('rect', args[1].add(0).readFloat(), args[1].add(4).readFloat());
  },
});
```

Once a slot is confirmed, write it into the pack as a named role
(`tools/offsetctl/src/commands/ui_pack.rs` writes roles from the engine's
`role` field) so it stops being a guess for everyone downstream.

## 3. Where each kind of change lives

| you want | class | why |
| --- | --- | --- |
| draw your own things per frame | `DefaultUIRendererCompositorStage` slot 6 (already used) | you own the frame |
| draw with the game's font and textures | `MinecraftUIRenderContext` (any of its 42 slots, once mapped) | it carries the render context every screen uses |
| add a control to the JSON UI tree | `UIComponent` (37 subclasses, 17 slots) | one subclass is one control |
| animate a control | `UIAnim` and its 7 subclasses (9 slots) | one subclass is one animation |
| react to a tap | `TouchControl` family and `InputDeviceMapper` (27 classes in `ui_input`) | where touches become actions |
| replace a whole screen | `BaseScreen` (94 slots) / `UIScene` (94 slots) | the screen root and its scene |

## 4. Keep the safety net

Whatever you add:

1. record the signature of the slot you hook,
2. check it before attaching (`src/sig.js` `matchesSignature`),
3. run `python3 tools/verify_offsets.py` before shipping,
4. add a test in `tests/` that the new entry carries a signature of at least 8
   fixed bytes — `tests/sig.test.js` already does this for the current hooks.
