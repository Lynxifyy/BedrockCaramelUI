'use strict';

// The overlay draws over the vanilla main menu, so its geometry is expressed
// as fractions of the viewport, taken from the shipped 26.60 menu (a 1280x720
// capture: 297 px wide buttons, 62 px tall, 12 px apart, first row at y=478).
// Fractions keep that alignment on any resolution or GUI scale.

const DEFAULT_MENU = {
  title: { centerX: 0.5, centerY: 0.245, width: 0.44, height: 0.105, text: 'CARAMEL UI', pixelSize: 0.058 },
  buttons: {
    centerX: 0.5,
    width: 0.232,
    height: 0.086,
    top: 0.664,
    gap: 0.017,
    labels: ['PLAY', 'SETTINGS', 'REALMS', 'MARKETPLACE'],
    pixelSize: 0.030,
  },
  footer: { centerX: 0.5, text: 'RGB', pixelSize: 0.006 },
  stripe: { height: 0.006 },
};

function number(value, fallback) {
  return typeof value === 'number' && Number.isFinite(value) ? value : fallback;
}

function text(value, fallback) {
  return typeof value === 'string' && value.length > 0 ? value : fallback;
}

function labelsOf(value, fallback) {
  if (!Array.isArray(value) || value.length === 0) {
    return fallback.slice();
  }
  const labels = [];
  for (const item of value) {
    labels.push(text(item, ''));
  }
  return labels;
}

/** Fills the missing parts of a menu config with the defaults. */
function normaliseMenu(menu) {
  const source = menu || {};
  const title = source.title || {};
  const buttons = source.buttons || {};
  const footer = source.footer || {};
  const stripe = source.stripe || {};
  return {
    title: {
      centerX: number(title.centerX, DEFAULT_MENU.title.centerX),
      centerY: number(title.centerY, DEFAULT_MENU.title.centerY),
      width: number(title.width, DEFAULT_MENU.title.width),
      height: number(title.height, DEFAULT_MENU.title.height),
      text: text(title.text, DEFAULT_MENU.title.text),
      pixelSize: number(title.pixelSize, DEFAULT_MENU.title.pixelSize),
    },
    buttons: {
      centerX: number(buttons.centerX, DEFAULT_MENU.buttons.centerX),
      width: number(buttons.width, DEFAULT_MENU.buttons.width),
      height: number(buttons.height, DEFAULT_MENU.buttons.height),
      top: number(buttons.top, DEFAULT_MENU.buttons.top),
      gap: number(buttons.gap, DEFAULT_MENU.buttons.gap),
      labels: labelsOf(buttons.labels, DEFAULT_MENU.buttons.labels),
      pixelSize: number(buttons.pixelSize, DEFAULT_MENU.buttons.pixelSize),
    },
    footer: {
      centerX: number(footer.centerX, DEFAULT_MENU.footer.centerX),
      text: text(footer.text, DEFAULT_MENU.footer.text),
      pixelSize: number(footer.pixelSize, DEFAULT_MENU.footer.pixelSize),
    },
    stripe: { height: number(stripe.height, DEFAULT_MENU.stripe.height) },
  };
}

function clampRect(rect, width, height) {
  const w = Math.max(1, Math.min(rect.w, width));
  const h = Math.max(1, Math.min(rect.h, height));
  const x = Math.max(0, Math.min(rect.x, width - w));
  const y = Math.max(0, Math.min(rect.y, height - h));
  return { x, y, w, h };
}

function centered(centerX, centerY, width, height, viewportWidth, viewportHeight) {
  return clampRect({
    x: centerX * viewportWidth - width / 2,
    y: centerY * viewportHeight - height / 2,
    w: width,
    h: height,
  }, viewportWidth, viewportHeight);
}

/**
 * Computes every rectangle the overlay draws for the main menu.
 *
 * Returns `null` when the viewport is unusable, so a bogus surface size can
 * never produce NaN geometry.
 */
function menuLayout(viewportWidth, viewportHeight, menuConfig) {
  const width = number(viewportWidth, 0);
  const height = number(viewportHeight, 0);
  if (width < 32 || height < 32) {
    return null;
  }
  const menu = normaliseMenu(menuConfig);

  const titleWidth = menu.title.width * width;
  const titleHeight = menu.title.height * height;
  const title = centered(menu.title.centerX, menu.title.centerY, titleWidth, titleHeight, width, height);

  const buttonWidth = menu.buttons.width * width;
  const buttonHeight = menu.buttons.height * height;
  const gap = menu.buttons.gap * height;
  const count = menu.buttons.labels.length;
  const stackHeight = count * buttonHeight + Math.max(0, count - 1) * gap;
  // `top` is the preferred first row; when the stack would run off the bottom
  // of the screen (short or wide viewports) the whole stack moves up.
  let stackTop = menu.buttons.top * height;
  const bottomLimit = height * 0.985;
  if (stackTop + stackHeight > bottomLimit) {
    stackTop = bottomLimit - stackHeight;
  }
  stackTop = Math.max(0, stackTop);
  const buttons = [];
  for (let index = 0; index < count; index += 1) {
    const top = stackTop + index * (buttonHeight + gap);
    buttons.push(clampRect({
      x: menu.buttons.centerX * width - buttonWidth / 2,
      y: top,
      w: buttonWidth,
      h: buttonHeight,
    }, width, height));
  }

  const stripeHeight = Math.max(1, menu.stripe.height * height);
  const stripeY = title.y + title.h + Math.max(2, height * 0.014);
  const footerY = stripeY + stripeHeight + Math.max(4, height * 0.030);

  return {
    viewport: { width, height },
    title: Object.assign({}, title, { text: menu.title.text, pixelSize: menu.title.pixelSize * height }),
    buttons: buttons.map((rect, index) => Object.assign({}, rect, {
      label: menu.buttons.labels[index],
      index,
      pixelSize: menu.buttons.pixelSize * height,
    })),
    stripe: { x: title.x, y: Math.max(0, stripeY), w: title.w, h: stripeHeight },
    footer: {
      centerX: menu.footer.centerX * width,
      centerY: Math.max(0, footerY),
      text: menu.footer.text,
      pixelSize: menu.footer.pixelSize * height,
    },
  };
}

/**
 * A small corner badge, drawn whenever the full menu is not: it proves the
 * overlay is alive and shows which route the detector last matched, which is
 * what a route has to be added to `detect.menuRoutes` for.
 */
function badgeLayout(viewportWidth, viewportHeight, route) {
  const width = number(viewportWidth, 0);
  const height = number(viewportHeight, 0);
  if (width < 32 || height < 32) {
    return null;
  }
  const w = Math.min(width * 0.34, 260 * (height / 720));
  const h = Math.min(height * 0.062, 46 * (height / 720));
  return {
    rect: { x: width * 0.012, y: height * 0.895 - h, w, h },
    title: 'CARAMEL UI',
    subtitle: route === null ? 'route: ?' : 'route: ' + route,
    pixelSize: Math.max(1, h * 0.26),
  };
}

module.exports = { DEFAULT_MENU, normaliseMenu, menuLayout, badgeLayout, clampRect };
