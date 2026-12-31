'use strict';

// Chooses which offset profile describes the libminecraftpe that is loaded.
//
// The bundle carries one profile per supported build. `librarySize` is the
// cheap, exact discriminator: it comes from the APK's own file, the game cannot
// be running a different build than the one whose library has that size, and
// reading it costs nothing next to hashing 340 MB on the device. The size only
// picks a candidate; the byte signatures in `main.js` still have to match
// before anything is hooked, so a repacked library of the same length is
// refused rather than hooked.

/** The profile whose library size equals `size`, or null. */
function pickBySize(profiles, size) {
  if (!Array.isArray(profiles) || typeof size !== 'number' || !Number.isFinite(size)) {
    return null;
  }
  for (const profile of profiles) {
    if (profile && profile.game && profile.game.librarySize === size) {
      return profile;
    }
  }
  return null;
}

/** The slot a profile names for a role, or null. */
function roleSlot(profile, className, role) {
  const klass = profile && profile.classes ? profile.classes[className] : null;
  if (!klass || !Array.isArray(klass.slots)) {
    return null;
  }
  for (const slot of klass.slots) {
    if (slot.role === role) {
      return slot;
    }
  }
  return null;
}

/**
 * The two hooks the overlay needs, as absolute addresses below `base`, or null
 * when the profile does not carry them.
 */
function hooksOf(profile) {
  const render = roleSlot(profile, 'DefaultUIRendererCompositorStage', 'render');
  const bindings = roleSlot(profile, 'OreUI::View', 'OnReadyForBindings');
  if (render === null || bindings === null) {
    return null;
  }
  return {
    render: { slot: render, address: parseInt(render.address, 16) },
    bindings: { slot: bindings, address: parseInt(bindings.address, 16) },
  };
}

/** One line per supported build, for the "this is not a supported version" error. */
function describe(profiles) {
  if (!Array.isArray(profiles) || profiles.length === 0) {
    return 'none';
  }
  return profiles
    .map((profile) => profile.game.versionLabel + ' (' + profile.game.librarySize + ' bytes)')
    .join(', ');
}

module.exports = { pickBySize, roleSlot, hooksOf, describe };
