// 설치된 VS Code 를 임시 프로필로 띄워 확장 명령을 실제로 돌린다(`npm run test:vscode`).
// VS Code 를 내려받지 않으려고 @vscode/test-electron 대신 실행 파일의 --extensionTestsPath 를 바로 쓴다.
import { spawnSync } from 'node:child_process';
import { cpSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { homedir, tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { findClangd } from '../stdioHost';
import { FILES } from './files';

const code = process.env.VSCODE_EXE ?? join(process.env.LOCALAPPDATA ?? '', 'Programs', 'Microsoft VS Code', 'Code.exe');
const clangd = findClangd();
if (!existsSync(code)) throw new Error(`VS Code 를 찾지 못했습니다(VSCODE_EXE): ${code}`);
if (!clangd) throw new Error('clangd 를 찾지 못했습니다(CLANGD_PATH)');

const installed = join(homedir(), '.vscode', 'extensions');
const dependency = readdirSync(installed).filter(n => n.startsWith('llvm-vs-code-extensions.vscode-clangd-')).sort().pop();
if (!dependency) throw new Error('vscode-clangd 확장이 설치돼 있지 않습니다');

const root = mkdtempSync(join(tmpdir(), 'clangd-assist-vscode-'));
const workspace = join(root, 'workspace');
const report = join(root, 'report.txt');
mkdirSync(join(workspace, '.vscode'), { recursive: true });
cpSync(join(installed, dependency), join(root, 'extensions', dependency), { recursive: true });
for (const [name, text] of Object.entries(FILES)) writeFileSync(join(workspace, name), text);
writeFileSync(join(workspace, 'compile_commands.json'), JSON.stringify(Object.keys(FILES).filter(f => f.endsWith('.cpp'))
    .map(file => ({ directory: workspace, file, arguments: ['clang++', '-std=c++17', '-c', file] }))));
writeFileSync(join(workspace, '.vscode', 'settings.json'),
    JSON.stringify({ 'clangd.path': clangd, 'clangd.checkUpdates': false, 'clangd.arguments': ['--background-index'] }));

// VS Code 터미널에서 돌리면 물려받는 값들이 Code.exe 를 Node 로 띄우거나 바깥 창에 붙인다
const env = Object.fromEntries(Object.entries(process.env).filter(([k]) => k !== 'ELECTRON_RUN_AS_NODE' && !k.startsWith('VSCODE_')));
const extension = resolve(__dirname, '..', '..', '..');
const result = spawnSync(code, [
    workspace,
    `--extensionDevelopmentPath=${extension}`,
    `--extensionTestsPath=${join(__dirname, 'suite.js')}`,
    `--user-data-dir=${join(root, 'user')}`,
    `--extensions-dir=${join(root, 'extensions')}`,
    '--disable-workspace-trust', '--skip-welcome', '--skip-release-notes', '--disable-updates',
], { env: { ...env, CLANGD_ASSIST_REPORT: report }, stdio: 'inherit', timeout: 600000 });

const text = existsSync(report) ? readFileSync(report, 'utf8') : '보고 파일이 없습니다(테스트가 시작되지 않았습니다)\n';
process.stdout.write(text);
rmSync(root, { recursive: true, force: true, maxRetries: 20, retryDelay: 200 });
process.exit(result.status === 0 && /실패 0\n$/.test(text) ? 0 : 1);
