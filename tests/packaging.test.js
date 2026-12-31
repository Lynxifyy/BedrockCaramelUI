'use strict';

// The launchers read manifest.json, not this repository, so the file is the
// contract: these tests hold it to the rules the loaders actually enforce and to
// the versions the shipped offset packs were built from. A manifest that drifts
// from either is a mod that imports and then does nothing.

const test = require('node:test');
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');

const ROOT = path.resolve(__dirname, '..');
const readJson = (relative) => JSON.parse(fs.readFileSync(path.join(ROOT, relative), 'utf8'));

const manifest = readJson('manifest.json');
const universe = readJson('packaging/universe.manifest.json');
const pkg = readJson('package.json');

const OFFSET_PACKS = fs.readdirSync(path.join(ROOT, 'offsets'))
  .filter((name) => /^mcpe-.*\.json$/.test(name))
  .sort()
  .map((name) => readJson(path.join('offsets', name)));

// LeviLauncher's MOD_NAME for a .mcmod, and universe-core::manifest::validate_id:
// one path segment of letters, digits, '.', '_' or '-', no leading dot.
const SAFE_SEGMENT = /^[A-Za-z0-9][A-Za-z0-9._-]*$/;
// universe-core::version::Version::parse
const DOTTED_VERSION = /^[vV]?[0-9]+(\.[0-9]+)*$/;

test('manifest.json is a preload-native package the launchers will accept', () => {
  assert.strictEqual(manifest.type, 'preload-native');
  assert.match(manifest.name, SAFE_SEGMENT, 'name is the mod folder name');
  assert.ok(manifest.version.trim(), 'version is not empty');
  assert.ok(manifest.author.trim(), 'author is shown in the mod list');
  assert.strictEqual(manifest.entry, 'libcaramelui.so');
  assert.ok(manifest.entry.endsWith('.so'));
  assert.ok(!manifest.entry.startsWith('/') && !manifest.entry.includes('..'));
});

test('the manifest names exactly the game builds the offsets were taken from', () => {
  const shipped = OFFSET_PACKS.map((pack) => pack.game.versionName).sort();
  assert.deepStrictEqual([...manifest.minecraft_versions].sort(), shipped);
  for (const version of manifest.minecraft_versions) {
    assert.match(version, /^[0-9]+(\.[0-9]+)*$/, `${version} is an exact version`);
  }
});

test('every file the manifest names ships in the package', () => {
  assert.ok(fs.existsSync(path.join(ROOT, manifest.icon)), 'the icon exists');
  assert.match(fs.readFileSync(path.join(ROOT, manifest.icon)).subarray(1, 4).toString(), /PNG/);
});

test('the .universe manifest is one the SweetLoader and RustyLoader engines accept', () => {
  assert.match(universe.id, SAFE_SEGMENT);
  assert.ok(!universe.id.startsWith('.'));
  assert.match(universe.version, DOTTED_VERSION);
  assert.match(universe.min_client_version, DOTTED_VERSION);
  // Only arm64-v8a packages load: universe-core refuses any other abi by name.
  assert.strictEqual(universe.abi, 'arm64-v8a');
  assert.deepStrictEqual(universe.native_libs, ['lib/libcaramelui.so']);
  assert.deepStrictEqual(universe.hooks, []);
  assert.deepStrictEqual(universe.berry_api_dependencies, []);
  assert.deepStrictEqual(universe.dependencies, []);
});

test('the .universe declares only capabilities the engine knows', () => {
  const known = new Set([
    'read_memory', 'write_memory', 'render_hook', 'network', 'file_system',
    'ui', 'entities', 'world', 'audio',
  ]);
  for (const permission of universe.permissions) {
    assert.ok(known.has(permission), `${permission} is a real permission`);
  }
  // write_memory is never granted to an unsigned package, and this mod does not ask
  // the host for it: its writes go through the gadget, which the host cannot gate.
  assert.ok(!universe.permissions.includes('write_memory'));
});

test('both manifests and package.json agree on the release', () => {
  assert.strictEqual(universe.version, manifest.version);
  assert.strictEqual(manifest.version, pkg.version);
  assert.strictEqual(universe.id, manifest.name.toLowerCase());
});

test('the native package and the library agree on the release', () => {
  assert.strictEqual(readJson('mod/manifest.json').version, manifest.version);
  // The library logs its own version from a header no packager rewrites, so it is
  // a second place to edit and the only one that cannot be derived.
  const header = fs.readFileSync(path.join(ROOT, 'mod/core/version.h'), 'utf8');
  const declared = header.match(/kVersion\[\]\s*=\s*"([^"]+)"/);
  assert.ok(declared, 'mod/core/version.h declares kVersion');
  assert.strictEqual(declared[1], manifest.version);
});
