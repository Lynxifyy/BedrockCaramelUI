'use strict';

// Chooses which offset profile describes the libminecraftpe that is loaded.
//
// The bundle carries one profile per supported build, and which one applies is
// decided by the bytes themselves: every candidate's
// `DefaultUIRendererCompositorStage::render` address is checked against its
// recorded signature, and the first profile whose bytes are really there wins.
// Nothing else can decide it.
//
// In particular the module size cannot. `Process.enumerateModules()[n].size` is
// the span the loader mapped, page-aligned and rounded up, not the length of the
// file in the APK — so comparing it with `game.librarySize` matched nothing on a
// device and the payload refused to run on every build it claimed to support.

/** The first profile `matches()` accepts, or null. */
function pickBySignature(profiles, matches) {
  if (!Array.isArray(profiles) || typeof matches !== 'function') {
    return null;
  }
  for (const profile of profiles) {
    if (profile && hooksOf(profile) !== null && matches(profile) === true) {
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

/**
 * One line per supported build, for the "this build is not supported" error.
 * The size is left out on purpose: it is not what the payload checks, and
 * printing it invited the wrong comparison in the first place.
 */
function describe(profiles) {
  if (!Array.isArray(profiles) || profiles.length === 0) {
    return 'none';
  }
  return profiles.map((profile) => profile.game.versionLabel).join(', ');
}

module.exports = { pickBySignature, roleSlot, hooksOf, describe };
