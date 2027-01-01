import * as path from 'path';

/** 배열 · null 이 아닌 객체인가. */
export const isPlainObject = (value: unknown): value is Record<string, unknown> => value !== null && typeof value === 'object' && !Array.isArray(value);

interface FileWriter {
    mkdir(folderPath: string, options: { recursive: true }): Promise<unknown>;
    writeFile(filePath: string, text: string, encoding: 'utf8'): Promise<void>;
    rename(from: string, to: string): Promise<void>;
}

/** 임시 파일에 쓰고 바꿔 넣는다. 쓰다 끊겨도 옛 내용이 남는다. */
export async function replaceFile(filePath: string, text: string, fileSystem: FileWriter): Promise<void> {
    await fileSystem.mkdir(path.dirname(filePath), { recursive: true });
    const temporaryPath = `${filePath}.tmp`;
    await fileSystem.writeFile(temporaryPath, text, 'utf8');
    await fileSystem.rename(temporaryPath, filePath);
}
