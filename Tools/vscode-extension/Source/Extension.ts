// 확장 진입점: 다섯 기능을 켠다.
import * as vscode from 'vscode';
import * as AssetGuid from './AssetGuid/AssetGuid';
import * as ClangdAssist from './ClangdAssist/ClangdAssist';
import * as CommentFold from './CommentFold/CommentFold';
import * as LaunchArgs from './LaunchArgs/LaunchArgs';
import * as ShaderAssist from './ShaderAssist/ShaderAssist';

export function activate(context: vscode.ExtensionContext): object {
    return {
        assetGuid: AssetGuid.activate(context),
        clangdAssist: ClangdAssist.activate(context),
        commentFold: CommentFold.activate(context),
        launchArgs: LaunchArgs.activate(context),
        shaderAssist: ShaderAssist.activate(context),
    };
}

export async function deactivate(): Promise<void> {
    await ShaderAssist.deactivate();
}
