// Move to Folder: 파일을 옮기고 그 파일을 가리키는 #include 를 함께 고친다.
import { fileURLToPath, pathToFileURL } from 'node:url';
import { FileIndex, includeChanges } from '../Text/Includes';
import { Lines } from '../../Common/CppText';
import { emptyResult, FeatureResult, Host } from '../Host';

const pathOf = (host: Host, uri: string): string => fileURLToPath(host.canonical(uri)).replace(/\\/g, '/');

const READ_CONCURRENCY = 32;

/** 한 번에 limit 개씩 돌린다(파일 수천 개를 한꺼번에 열지 않게). 결과는 넣은 순서다. */
export async function mapLimit<T, R>(items: T[], limit: number, run: (item: T) => Promise<R>): Promise<R[]> {
    const results = new Array<R>(items.length);
    let next = 0;
    const worker = async (): Promise<void> => {
        while (next < items.length) {
            const at = next++;
            results[at] = await run(items[at]);
        }
    };
    await Promise.all(Array.from({ length: Math.min(limit, items.length) }, worker));
    return results;
}

/** files 는 작업 영역의 C++ 파일 URI 전부, folder 는 대상 폴더의 절대 경로. */
export async function moveToFolder(host: Host, uri: string, folder: string, files: string[]): Promise<FeatureResult> {
    const oldPath = pathOf(host, uri);
    const newPath = `${folder.replace(/\\/g, '/').replace(/\/$/, '')}/${oldPath.split('/').pop()}`;
    if (newPath.toLowerCase() === oldPath.toLowerCase()) return emptyResult('이미 그 폴더에 있습니다');
    const paths = new Map(files.map(f => [pathOf(host, f), host.canonical(f)]));
    const index = new FileIndex([...paths.keys()]);
    // 목록에 없으면 같은 끝 경로의 다른 파일을 가리키는 include 를 이 파일 것으로 보게 된다
    if (!index.has(oldPath)) return emptyResult('작업 영역의 C++ 파일 목록에 없는 파일(build · out · .cache)은 옮기지 않습니다');
    if (index.has(newPath)) return emptyResult('대상 폴더에 같은 이름의 파일이 있습니다');
    const result = emptyResult();
    result.rename = { from: host.canonical(uri), to: pathToFileURL(newPath).href };
    const entries = [...paths];
    const texts = await mapLimit(entries, READ_CONCURRENCY, ([, fileUri]) => host.read(fileUri));
    for (const [at, [path, fileUri]] of entries.entries()) {
        const text = texts[at];
        const { edits, unresolved } = includeChanges(path, text, oldPath, newPath, index);
        if (edits.length) result.edits.set(fileUri, { text, edits });
        const lines = new Lines(text);
        for (const offset of unresolved) {
            result.unresolved.push({ uri: fileUri, position: lines.positionAt(offset), reason: '어느 파일인지 · 새 include 경로를 정할 수 없습니다' });
        }
    }
    result.unresolved.push({ uri: result.rename.from, position: { line: 0, character: 0 }, reason: 'CMake 같은 빌드 설정의 파일 목록은 고치지 않습니다' });
    return result;
}
