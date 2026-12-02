// Builds Pandu RigStudio for Android: build/android/PanduRigStudio.apk (sideload: install on the phone and open).
//   node build-android.mjs [--abi arm64-v8a,x86_64] [--debug] [--clean] [--no-db] [--db <file>]
// The same C++ code as the Windows app (src/, platform layer plat_android.cpp), Dear ImGui with OpenGL ES 3.0,
// a NativeActivity (RigActivity.java adds the file picker and the keyboard). The database ships inside the APK.
// Needs (once, offline afterwards): JDK 17 and the Android SDK with platforms;android-34, build-tools;34.0.0 and
// ndk;27.2.12479018. Default places: ANDROID_HOME or %USERPROFILE%\tools\android-sdk, JAVA_HOME or %USERPROFILE%\tools\jdk17.
// Signing: PANDU_KEYSTORE + PANDU_KEYSTORE_PASS (release key, kept outside the repository), otherwise a local debug key.
import fs from 'node:fs';
import path from 'node:path';
import os from 'node:os';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const HERE = path.dirname(fileURLToPath(import.meta.url)), ROOT = HERE;
const TP = path.join(HERE, 'third_party'), SRC = path.join(HERE, 'src'), AND = path.join(HERE, 'android');
const OUT = path.join(HERE, 'build', 'android'), OBJ = path.join(OUT, 'obj');
const arg = k => { const i = process.argv.indexOf(k); return i > 0 ? process.argv[i + 1] : null; };
const debug = process.argv.includes('--debug'), noDb = process.argv.includes('--no-db');
const ABIS = (arg('--abi') || 'arm64-v8a').split(',');
const API = 26, win = process.platform === 'win32', exe = n => n + (win ? '.exe' : ''), bat = n => n + (win ? '.bat' : '');
const SDK = process.env.ANDROID_HOME || process.env.ANDROID_SDK_ROOT || path.join(os.homedir(), 'tools', 'android-sdk');
const JDK = process.env.JAVA_HOME || path.join(os.homedir(), 'tools', 'jdk17');
const BT = path.join(SDK, 'build-tools', '34.0.0'), PLATFORM = path.join(SDK, 'platforms', 'android-34', 'android.jar');
const NDK = process.env.ANDROID_NDK_HOME || path.join(SDK, 'ndk', '27.2.12479018');
const LLVM = path.join(NDK, 'toolchains', 'llvm', 'prebuilt', win ? 'windows-x86_64' : process.platform === 'darwin' ? 'darwin-x86_64' : 'linux-x86_64', 'bin');
const missing = [[JDK, 'JDK 17 (JAVA_HOME)'], [BT, 'Android build-tools 34.0.0'], [PLATFORM, 'Android platform 34'], [LLVM, 'Android NDK 27.2.12479018']].filter(([p]) => !fs.existsSync(p));
if (missing.length) {
  console.error('Missing: ' + missing.map(m => m[1]).join(', '));
  console.error(`Install them once with the SDK manager (you accept the Android SDK license there):\n  ${path.join(SDK, 'cmdline-tools', 'latest', 'bin', bat('sdkmanager'))} --sdk_root="${SDK}" --licenses\n  ${path.join(SDK, 'cmdline-tools', 'latest', 'bin', bat('sdkmanager'))} --sdk_root="${SDK}" "platforms;android-34" "build-tools;34.0.0" "ndk;27.2.12479018"`);
  process.exit(1);
}
const env = { ...process.env, JAVA_HOME: JDK, PATH: path.join(JDK, 'bin') + path.delimiter + process.env.PATH };
if (process.argv.includes('--clean')) fs.rmSync(OUT, { recursive: true, force: true });
fs.mkdirSync(OBJ, { recursive: true });
const run = (cmd, args, opts = {}) => new Promise((res, rej) => { const p = spawn(cmd, args, { env, stdio: ['ignore', 'inherit', 'inherit'], ...opts }); p.on('close', c => c ? rej(new Error(`${path.basename(cmd)} failed (${c})`)) : res()); p.on('error', rej); });
const JAVA = path.join(JDK, 'bin', exe('java'));   // d8 and apksigner run from their jars (the .bat wrappers break on paths with spaces)

// ---------------------------------------------------------------- 1. native library per ABI
const TRIPLE = { 'arm64-v8a': 'aarch64-linux-android', 'armeabi-v7a': 'armv7a-linux-androideabi', 'x86_64': 'x86_64-linux-android', 'x86': 'i686-linux-android' };
const GLUE = path.join(NDK, 'sources', 'android', 'native_app_glue');
const fontDir = path.join(TP, 'fonts').replace(/\\/g, '/');
const inc = ['-I' + SRC, '-I' + path.join(TP, 'imgui'), '-I' + path.join(TP, 'miniz'), '-I' + path.join(TP, 'sqlite'), '-I' + TP, '-I' + GLUE];
const opt = debug ? ['-O0', '-g'] : ['-O2', '-DNDEBUG'];
const prefixMap = [[HERE, '.'], [NDK, 'ndk']].flatMap(([p, to]) => [p, p.replace(/\\/g, '/')].map(q => `-ffile-prefix-map=${q}=${to}`));   // no local paths in the binary
const common = ['-fPIC', '-ffunction-sections', '-fdata-sections', '-DIMGUI_IMPL_OPENGL_ES3', ...prefixMap];
const units = [
  ...['imgui.cpp', 'imgui_draw.cpp', 'imgui_tables.cpp', 'imgui_widgets.cpp', 'imgui_impl_opengl3.cpp'].map(n => ({ f: path.join(TP, 'imgui', n), cxx: true, flags: ['-O2', '-std=c++20'], tp: true })),
  { f: path.join(TP, 'miniz', 'miniz.c'), flags: ['-O2'], tp: true },
  { f: path.join(TP, 'sqlite', 'sqlite3.c'), flags: ['-O2', '-DSQLITE_THREADSAFE=0', '-DSQLITE_OMIT_LOAD_EXTENSION', '-DSQLITE_ENABLE_FTS5', '-DSQLITE_DEFAULT_MEMSTATUS=0'], tp: true },
  { f: path.join(TP, 'ufbx.c'), flags: ['-O2'], tp: true },
  { f: path.join(GLUE, 'android_native_app_glue.c'), flags: ['-O2'], tp: true },
  ...fs.readdirSync(SRC).filter(n => n.endsWith('.cpp') && n !== 'plat_win.cpp').map(n => ({ f: path.join(SRC, n), cxx: true, flags: [...opt, '-std=c++20', '-Wall', '-Wno-unused-function', '-Wno-missing-field-initializers', '-Wno-deprecated-declarations', '-Wno-unused-variable', '-Wno-unused-but-set-variable', '-Wno-sign-compare', `-DRS_FONT_DIR="${fontDir}"`] })),
];
const headers = [...fs.readdirSync(SRC).filter(n => /\.(h|inc)$/.test(n)).map(n => path.join(SRC, n)), path.join(TP, 'imgui', 'imconfig.h')].map(f => fs.statSync(f).mtimeMs);
const newestHeader = Math.max(0, ...headers);
const libDir = path.join(OUT, 'apk', 'lib'); const compdb = [];
for (const abi of ABIS) {
  const target = `--target=${TRIPLE[abi]}${API}`, CC = path.join(LLVM, exe('clang')), CXX = path.join(LLVM, exe('clang++'));
  const objOf = u => path.join(OBJ, abi, path.relative(HERE, u.f).replace(/[\\/:]/g, '_').replace(/^\.\._/, '') + (u.tp ? '' : debug ? '.d' : '.r') + '.o');
  fs.mkdirSync(path.join(OBJ, abi), { recursive: true });
  const stale = u => { const o = objOf(u); if (!fs.existsSync(o)) return true; const t = fs.statSync(o).mtimeMs; return fs.statSync(u.f).mtimeMs > t || (!u.tp && newestHeader > t) || (u.tp && fs.statSync(path.join(TP, 'imgui', 'imconfig.h')).mtimeMs > t); };
  const todo = units.filter(stale);
  console.log(`Pandu RigStudio Android ${abi}: ${todo.length} of ${units.length} units to compile`);
  let i = 0, failed = null;
  await Promise.all(Array.from({ length: Math.max(2, os.cpus().length) }, async () => {
    while (i < todo.length && !failed) { const u = todo[i++]; try { await run(u.cxx ? CXX : CC, [target, '-c', u.f, '-o', objOf(u), ...inc, ...common, ...u.flags]); process.stdout.write('.'); } catch (e) { failed = `${path.basename(u.f)}: ${e.message}`; } }
  }));
  console.log('');
  if (failed) { console.error('build failed: ' + failed); process.exit(1); }
  fs.mkdirSync(path.join(libDir, abi), { recursive: true }); fs.mkdirSync(path.join(OUT, 'sym', abi), { recursive: true });
  // linked with symbols into build/android/sym/<abi> (for ndk-stack / lldb), then stripped into the APK (release)
  const sym = path.join(OUT, 'sym', abi, 'librigstudio.so'), shipped = path.join(libDir, abi, 'librigstudio.so');
  await run(CXX, [target, '-shared', '-o', sym, ...units.map(objOf), '-u', 'ANativeActivity_onCreate', '-Wl,--gc-sections', '-Wl,-z,max-page-size=16384', '-Wl,--build-id',
    '-static-libstdc++', '-landroid', '-llog', '-lEGL', '-lGLESv3', '-lm']);
  if (debug) fs.copyFileSync(sym, shipped); else await run(path.join(LLVM, exe('llvm-strip')), ['--strip-unneeded', '-o', shipped, sym]);
  compdb.push(...units.filter(u => !u.tp).map(u => ({ directory: HERE, file: u.f, arguments: [CXX, target, '-c', u.f, ...inc, ...common, ...u.flags] })));
  console.log(`  lib/${abi}/librigstudio.so ${(fs.statSync(path.join(libDir, abi, 'librigstudio.so')).size / 1048576).toFixed(1)} MB`);
}

fs.writeFileSync(path.join(OUT, 'compile_commands.json'), JSON.stringify(compdb, null, 1));   // clangd: --compile-commands-dir=build/android

// ---------------------------------------------------------------- 2. Java -> dex
const JOUT = path.join(OUT, 'java'); fs.rmSync(JOUT, { recursive: true, force: true }); fs.mkdirSync(JOUT, { recursive: true });
const javaFiles = []; const walk = d => { for (const e of fs.readdirSync(d, { withFileTypes: true })) { const p = path.join(d, e.name); if (e.isDirectory()) walk(p); else if (p.endsWith('.java')) javaFiles.push(p); } }; walk(path.join(AND, 'java'));
await run(path.join(JDK, 'bin', exe('javac')), ['-source', '8', '-target', '8', '-nowarn', '-Xlint:-options', '-classpath', PLATFORM, '-d', JOUT, ...javaFiles]);
const classes = []; const walkC = d => { for (const e of fs.readdirSync(d, { withFileTypes: true })) { const p = path.join(d, e.name); if (e.isDirectory()) walkC(p); else if (p.endsWith('.class')) classes.push(p); } }; walkC(JOUT);
await run(JAVA, ['-cp', path.join(BT, 'lib', 'd8.jar'), 'com.android.tools.r8.D8', '--min-api', String(API), '--lib', PLATFORM, '--output', path.join(OUT, 'apk'), ...classes]);

// ---------------------------------------------------------------- 3. resources, assets, package, sign
const RES = path.join(OUT, 'res'); fs.rmSync(RES, { recursive: true, force: true }); fs.mkdirSync(path.join(RES, 'mipmap-xxxhdpi'), { recursive: true });
const ico = fs.readFileSync(path.join(HERE, 'res', 'rigstudio.ico')); const off = ico.readUInt32LE(18), len = ico.readUInt32LE(14);
fs.writeFileSync(path.join(RES, 'mipmap-xxxhdpi', 'ic_launcher.png'), ico.subarray(off, off + len));   // the PNG inside the icon (256 px)
const ASSETS = path.join(OUT, 'assets'); fs.mkdirSync(ASSETS, { recursive: true });
const dbArg = process.argv.indexOf('--db');   // --db <file>: another database as the APK's rigstudio.db
const db = dbArg > 0 ? path.resolve(process.argv[dbArg + 1]) : path.join(ROOT, 'data', 'rigstudio.db'), dbOut = path.join(ASSETS, 'rigstudio.db');
const capoeira = path.join(ROOT, 'data', 'data', 'animations', 'Capoeira (1).fbx');
const capoeiraOut = path.join(ASSETS, 'animations', 'Capoeira (1).fbx');
if (!fs.existsSync(capoeira)) { console.error('Missing bundled animation: ' + path.relative(ROOT, capoeira)); process.exit(1); }
fs.mkdirSync(path.dirname(capoeiraOut), { recursive: true });
fs.copyFileSync(capoeira, capoeiraOut);
console.log('database: ' + path.relative(ROOT, db));
if (noDb) fs.rmSync(dbOut, { force: true });
else if (!fs.existsSync(dbOut) || fs.statSync(dbOut).size !== fs.statSync(db).size || fs.statSync(dbOut).mtimeMs < fs.statSync(db).mtimeMs) fs.copyFileSync(db, dbOut);
const AAPT2 = path.join(BT, exe('aapt2')), AAPT = path.join(BT, exe('aapt'));
await run(AAPT2, ['compile', '--dir', RES, '-o', path.join(OUT, 'res.zip')]);
const unsigned = path.join(OUT, 'unsigned.apk'), aligned = path.join(OUT, 'aligned.apk'), apk = path.join(OUT, 'PanduRigStudio.apk');
await run(AAPT2, ['link', '-o', unsigned, '-I', PLATFORM, '--manifest', path.join(AND, 'AndroidManifest.xml'), '--rename-manifest-package', 'com.pandurigstudio.app', '-A', ASSETS, '-0', 'db', '-0', 'fbx', ...(debug ? ['--debug-mode'] : []), '--min-sdk-version', String(API), '--target-sdk-version', '34', path.join(OUT, 'res.zip')]);
// classes.dex and lib/<abi>/librigstudio.so (paths inside the APK = paths relative to the apk staging folder)
await run(AAPT, ['add', unsigned, 'classes.dex', ...ABIS.map(a => `lib/${a}/librigstudio.so`)], { cwd: path.join(OUT, 'apk') });
await run(path.join(BT, exe('zipalign')), ['-f', '-p', '4', unsigned, aligned]);
const releaseKs = process.env.PANDU_KEYSTORE;
if (releaseKs && !process.env.PANDU_KEYSTORE_PASS) { console.error('PANDU_KEYSTORE_PASS is not set'); process.exit(1); }
const ks = releaseKs || path.join(os.homedir(), '.android', 'pandu-rigstudio-debug.keystore');
if (!releaseKs && !fs.existsSync(ks)) {
  fs.mkdirSync(path.dirname(ks), { recursive: true });
  await run(path.join(JDK, 'bin', exe('keytool')), ['-genkeypair', '-keystore', ks, '-storepass', 'android', '-keypass', 'android', '-alias', 'rigstudio', '-keyalg', 'RSA', '-keysize', '2048', '-validity', '10000', '-dname', 'CN=Pandu RigStudio Debug']);
}
await run(JAVA, ['-jar', path.join(BT, 'lib', 'apksigner.jar'), 'sign', '--ks', ks, ...(releaseKs ? ['--ks-pass', 'env:PANDU_KEYSTORE_PASS', '--key-pass', 'env:PANDU_KEYSTORE_PASS', '--ks-key-alias', 'pandu'] : ['--ks-pass', 'pass:android', '--key-pass', 'pass:android', '--ks-key-alias', 'rigstudio']), '--out', apk, aligned]);
fs.rmSync(unsigned, { force: true }); fs.rmSync(aligned, { force: true });
console.log(`built ${path.relative(process.cwd(), apk)} (${(fs.statSync(apk).size / 1048576).toFixed(0)} MB, ${ABIS.join(', ')})`);
