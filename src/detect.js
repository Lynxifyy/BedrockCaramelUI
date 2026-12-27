'use strict';

// Decides whether the overlay should draw.
//
// Two independent signals say "the menu is on screen":
//  * the UI compositor stage renders every frame the interface is visible, and
//  * OreUI publishes a route name when a view binds (the main menu is one such
//    route; in-game there is no UI view, so its route goes stale).
// The overlay draws only while a route that looks like a menu is fresh, and
// falls back to "the UI stage ran recently" when no route was ever seen.

const DEFAULT_ROUTES = ['play', 'main_menu', 'mainmenu', 'menu', 'title', 'start'];

function number(value, fallback) {
  return typeof value === 'number' && Number.isFinite(value) ? value : fallback;
}

function patternsOf(value, fallback) {
  if (!Array.isArray(value) || value.length === 0) {
    return fallback.slice();
  }
  const patterns = [];
  for (const item of value) {
    if (typeof item === 'string' && item.length > 0) {
      patterns.push(item.toLowerCase());
    }
  }
  return patterns.length > 0 ? patterns : fallback.slice();
}

/** True when any of `strings` contains any of `patterns` (case-insensitive). */
function matchesRoute(strings, patterns) {
  for (const value of strings) {
    const lowered = String(value).toLowerCase();
    for (const pattern of patterns) {
      if (lowered.includes(pattern)) {
        return String(value);
      }
    }
  }
  return null;
}

/**
 * @param {object} config `{ detect: { menuRoutes, routeTtlMs, frameTtlMs, override, fallbackToUiFrame } }`
 * @param {function} [clock] milliseconds source, injectable for tests.
 */
function makeDetector(config, clock) {
  const settings = (config && config.detect) || {};
  const menuRoutes = patternsOf(settings.menuRoutes, DEFAULT_ROUTES);
  const routeTtlMs = number(settings.routeTtlMs, 1500);
  const frameTtlMs = number(settings.frameTtlMs, 400);
  const fallbackToUiFrame = settings.fallbackToUiFrame !== false;
  const now = typeof clock === 'function' ? clock : () => Date.now();

  let override = settings.override === 'on' || settings.override === 'off' ? settings.override : 'auto';
  let lastFrameAt = -Infinity;
  let lastRouteAt = -Infinity;
  let lastRoute = null;
  let lastMatchAt = -Infinity;
  const routes = [];
  const seen = new Set();

  function remember(values) {
    for (const value of values) {
      const key = String(value);
      if (key.length >= 3 && key.length <= 96 && !seen.has(key) && routes.length < 128) {
        seen.add(key);
        routes.push(key);
      }
    }
  }

  return {
    /** Called from the compositor stage hook: the interface rendered this frame. */
    noteUiFrame() {
      lastFrameAt = now();
    },

    /** Called from the OreUI view hook with the strings found on the view. */
    noteRoute(values) {
      const list = (values || []).filter((value) => typeof value === 'string');
      remember(list);
      const match = matchesRoute(list, menuRoutes);
      if (match !== null) {
        lastRoute = match;
        lastRouteAt = now();
        lastMatchAt = now();
      }
      return match;
    },

    /** Should the overlay draw right now? */
    isMenu() {
      if (override === 'on') {
        return true;
      }
      if (override === 'off') {
        return false;
      }
      const time = now();
      if (lastRoute !== null && time - lastRouteAt <= routeTtlMs) {
        return true;
      }
      if (!fallbackToUiFrame) {
        return false;
      }
      return time - lastFrameAt <= frameTtlMs;
    },

    /** Diagnostic snapshot for `caramel.state()`. */
    state() {
      const time = now();
      return {
        override,
        menu: this.isMenu(),
        route: lastRoute,
        routeAgeMs: lastRoute === null ? null : Math.round(time - lastRouteAt),
        lastMatchAgeMs: lastMatchAt === -Infinity ? null : Math.round(time - lastMatchAt),
        frameAgeMs: lastFrameAt === -Infinity ? null : Math.round(time - lastFrameAt),
        routes: routes.slice(),
      };
    },

    routes() {
      return routes.slice();
    },

    /** Forces the overlay on/off, or returns to automatic detection. */
    setOverride(mode) {
      if (mode === 'on' || mode === 'off' || mode === 'auto') {
        override = mode;
      }
      return override;
    },

    get override() {
      return override;
    },
  };
}

module.exports = { DEFAULT_ROUTES, matchesRoute, makeDetector };
