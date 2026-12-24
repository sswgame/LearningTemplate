// Move to Folder: 파일을 옮기고 그 파일을 가리키는 #include 를 함께 고친다.
import { fileURLToPath, pathToFileURL } from 'node:url';
import { includeChanges } from '../core/includes';
import { Lines } from '../core/text';
import { emptyResult, FeatureResult, Host } from './host';

const pathOf = (host: Host, uri: string): string => fileURLToPath(host.canonical(uri)).replace(/\\/g, '/');

/** files 는 작업 영역의 C++ 파일 URI 전부, folder 는 대상 폴더의 절대 경로. */
export async function moveToFolder(host: Host, uri: string, folder: string, files: string[]): Promise<FeatureResult> {
    const oldPath = pathOf(host, uri);
    const newPath = `${folder.replace(/\\/g, '/').replace(/\/$/, '')}/${oldPath.split('/').pop()}`;
    if (newPath.toLowerCase() === oldPath.toLowerCase()) return emptyResult('이미 그 폴더에 있습니다');
    const paths = new Map(files.map(f => [pathOf(host, f), host.canonical(f)]));
    if ([...paths.keys()].some(p => p.toLowerCase() === newPath.toLowerCase())) return emptyResult('대상 폴더에 같은 이름의 파일이 있습니다');
    const result = emptyResult();
    result.rename = { from: host.canonical(uri), to: pathToFileURL(newPath).href };
    for (const [path, fileUri] of paths) {
        const text = await host.read(fileUri);
        const { edits, unresolved } = includeChanges(path, text, oldPath, newPath, [...paths.keys()]);
        if (edits.length) result.edits.set(fileUri, { text, edits });
        const lines = new Lines(text);
        for (const offset of unresolved) {
            result.unresolved.push({ uri: fileUri, position: lines.positionAt(offset), reason: '어느 파일인지 · 새 include 경로를 정할 수 없습니다' });
        }
    }
    result.unresolved.push({ uri: result.rename.from, position: { line: 0, character: 0 }, reason: 'CMake 같은 빌드 설정의 파일 목록은 고치지 않습니다' });
    return result;
}
