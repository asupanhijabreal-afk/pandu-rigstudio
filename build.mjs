// Builds Pandu RigStudio (Windows, C++20 + Dear ImGui + GLFW + OpenGL 3.3) with MinGW-w64 g++.
//   node build.mjs            release build  -> build/PanduRigStudio.exe
//   node build.mjs --debug    -O0 -g, console window
//   node build.mjs --clean    rebuild everything
// Toolchain: g++ in PATH, or MINGW=<dir with bin\g++.exe> (default C:\Users\<you>\tools\mingw64).
// Third-party code (third_party) is compiled once and cached in build/obj.
import fs from 'node:fs';
import path from 'node:path';
import os from 'node:os';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const HERE = path.dirname(fileURLToPath(import.meta.url)), TP = path.join(HERE, 'third_party'), SRC = path.join(HERE, 'src');
const OUT = path.join(HERE, 'build'), OBJ = path.join(OUT, 'obj');
const debug = process.argv.includes('--debug'), clean = process.argv.includes('--clean');
const mingw = process.env.MINGW || path.join(os.homedir(), 'tools', 'mingw64');
const bin = fs.existsSync(path.join(mingw, 'bin', 'g++.exe')) ? path.join(mingw, 'bin') : '';
const GXX = bin ? path.join(bin, 'g++.exe') : 'g++', GCC = bin ? path.join(bin, 'gcc.exe') : 'gcc', WINDRES = bin ? path.join(bin, 'windres.exe') : 'windres';
const env = { ...process.env, PATH: (bin ? bin + path.delimiter : '') + process.env.PATH };
if (clean) fs.rmSync(OUT, { recursive: true, force: true });
fs.mkdirSync(OBJ, { recursive: true });

const opt = debug ? ['-O0', '-g'] : ['-O2', '-DNDEBUG'];
const prefixMap = [HERE, HERE.replace(/\\/g, '/')].map(p => `-ffile-prefix-map=${p}=.`);   // no local paths in the binary
const inc = ['-I' + SRC, '-I' + path.join(TP, 'imgui'), '-I' + path.join(TP, 'glfw', 'include'), '-I' + path.join(TP, 'miniz'), '-I' + path.join(TP, 'sqlite'), '-I' + TP];
const glfw = ['context', 'init', 'input', 'monitor', 'platform', 'vulkan', 'window', 'egl_context', 'osmesa_context', 'null_init', 'null_monitor', 'null_window', 'null_joystick',
  'win32_init', 'win32_joystick', 'win32_module', 'win32_monitor', 'win32_thread', 'win32_time', 'win32_window', 'wgl_context'].map(n => path.join(TP, 'glfw', 'src', n + '.c'));
const units = [
  ...glfw.map(f => ({ f, cc: GCC, flags: ['-D_GLFW_WIN32', '-O2'], tp: true })),
  ...['imgui.cpp', 'imgui_draw.cpp', 'imgui_tables.cpp', 'imgui_widgets.cpp', 'imgui_impl_glfw.cpp', 'imgui_impl_opengl3.cpp'].map(n => ({ f: path.join(TP, 'imgui', n), cc: GXX, flags: ['-O2', '-std=c++20'], tp: true })),
  { f: path.join(TP, 'miniz', 'miniz.c'), cc: GCC, flags: ['-O2'], tp: true },
  { f: path.join(TP, 'sqlite', 'sqlite3.c'), cc: GCC, flags: ['-O2', '-DSQLITE_THREADSAFE=0', '-DSQLITE_OMIT_LOAD_EXTENSION', '-DSQLITE_ENABLE_FTS5', '-DSQLITE_DEFAULT_MEMSTATUS=0'], tp: true },
  { f: path.join(TP, 'ufbx.c'), cc: GCC, flags: ['-O2'], tp: true },
  ...fs.readdirSync(SRC).filter(n => n.endsWith('.cpp') && n !== 'plat_android.cpp').map(n => ({ f: path.join(SRC, n), cc: GXX, flags: [...opt, '-std=c++20', '-Wall', '-Wno-unused-function', '-Wno-missing-field-initializers', '-Wno-deprecated-declarations', `-DRS_FONT_DIR="${path.join(TP, 'fonts').replace(/\\/g, '/')}"`] })),
];
const headers = [...fs.readdirSync(SRC).filter(n => /\.(h|inc)$/.test(n)).map(n => path.join(SRC, n)), path.join(TP, 'imgui', 'imconfig.h')].map(f => fs.statSync(f).mtimeMs);
const newestHeader = Math.max(0, ...headers);
const objOf = u => path.join(OBJ, path.relative(HERE, u.f).replace(/[\\/:]/g, '_') + (u.tp ? '' : debug ? '.d' : '.r') + '.o');
const stale = u => { const o = objOf(u); if (!fs.existsSync(o)) return true; const t = fs.statSync(o).mtimeMs; return fs.statSync(u.f).mtimeMs > t || (!u.tp && newestHeader > t); };
const run = (cmd, args) => new Promise((res, rej) => { const p = spawn(cmd, args, { env, stdio: ['ignore', 'inherit', 'inherit'] }); p.on('close', c => c ? rej(new Error(`${path.basename(cmd)} failed (${c})`)) : res()); p.on('error', rej); });

// clangd: build/compile_commands.json, see .clangd
fs.writeFileSync(path.join(OUT, 'compile_commands.json'), JSON.stringify(units.filter(u => !u.tp).map(u => ({ directory: HERE, file: u.f, arguments: [u.cc, '-c', u.f, ...inc, ...u.flags] })), null, 1));
const todo = units.filter(stale);
console.log(`Pandu RigStudio: ${todo.length} of ${units.length} units to compile (${debug ? 'debug' : 'release'})`);
const jobs = Math.max(2, os.cpus().length);
let i = 0, failed = null;
await Promise.all(Array.from({ length: jobs }, async () => {
  while (i < todo.length && !failed) {
    const u = todo[i++];
    try { await run(u.cc, ['-c', u.f, '-o', objOf(u), ...inc, ...prefixMap, ...u.flags]); process.stdout.write('.'); } catch (e) { failed = `${path.basename(u.f)}: ${e.message}`; }
  }
}));
console.log('');
if (failed) { console.error('build failed: ' + failed); process.exit(1); }

// icon + version resource
const rc = path.join(HERE, 'res', 'rigstudio.rc'), res = path.join(OBJ, 'res.o');
const objs = units.map(objOf);
if (fs.existsSync(rc)) { if (!fs.existsSync(res) || fs.statSync(rc).mtimeMs > fs.statSync(res).mtimeMs) await run(WINDRES, [rc, '-O', 'coff', '-o', res]); objs.push(res); }
const outArg = process.argv.indexOf('--out'), exe = outArg > 0 ? path.resolve(process.argv[outArg + 1]) : path.join(OUT, 'PanduRigStudio.exe');   // --out: another file (when the exe is open)
await run(GXX, [...objs, '-o', exe, ...(debug ? ['-mconsole'] : ['-mwindows', '-s']), '-static', '-static-libgcc', '-static-libstdc++',
  '-lopengl32', '-lgdi32', '-lcomdlg32', '-lole32', '-luuid', '-lshell32', '-ldwmapi', '-limm32']);
console.log(`built ${path.relative(process.cwd(), exe)} (${(fs.statSync(exe).size / 1048576).toFixed(1)} MB)`);
