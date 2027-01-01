import * as vscode from 'vscode';

/** @p pattern 에 맞는 파일이 생기거나 바뀌거나 지워지면 @p onEvent 를 부른다. 돌려준 것을 버리면 감시가 끝난다. */
export function watchFiles(pattern: vscode.GlobPattern, onEvent: (uri: vscode.Uri) => void): vscode.Disposable {
    const watcher = vscode.workspace.createFileSystemWatcher(pattern);
    watcher.onDidCreate(onEvent);
    watcher.onDidChange(onEvent);
    watcher.onDidDelete(onEvent);
    return watcher;
}
