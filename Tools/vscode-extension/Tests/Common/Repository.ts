/** 테스트가 저장소의 실제 데이터를 읽어 대조하는 창구 */
import * as fs from 'fs';
import * as path from 'path';

import { kExtensionRoot } from '../../Source/Common/ExtensionRoot';

/** 확장이 든 저장소의 루트 */
export const kRepositoryRoot = path.join(kExtensionRoot, '../..');

export function readRepositoryFile(filePath: string): string {
    return fs.readFileSync(path.join(kRepositoryRoot, filePath), 'utf8');
}
