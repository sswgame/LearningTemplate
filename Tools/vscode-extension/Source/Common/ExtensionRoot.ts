import * as path from 'path';

/** 확장 폴더의 절대 경로(`out/Source/Common` 에서 세 단계 위). 확장에 든 데이터 파일은 모두 여기서 찾는다. */
export const kExtensionRoot = path.resolve(__dirname, '../../..');
