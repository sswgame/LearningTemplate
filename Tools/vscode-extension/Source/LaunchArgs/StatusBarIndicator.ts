/**
 * @file StatusBarIndicator.ts
 * @brief 상태 표시줄에 "지금 넘기는 인자 수" 를 띄웁니다. 누르면 Launch Args 패널이 열립니다.
 * @details CMake Tools 의 디버그 · 실행 버튼은 상태 표시줄에 있지만, 그 버튼이 어떤 인자로 띄울지는 보이지 않습니다.
 *          이 항목이 그 옆에서 "인자 3개" 처럼 알리고, 마우스를 올리면 명령줄 전체를 보입니다.
 */

import * as vscode from 'vscode';

import type { LaunchArgumentController } from './LaunchArgumentController';

/**
 * @brief 상태 표시줄 항목 하나입니다. 컨트롤러의 화면 상태가 바뀔 때마다 글을 고칩니다.
 */
export class StatusBarIndicator {
    /** @brief 컨트롤러입니다. */
    private _controller: LaunchArgumentController;
    /** @brief 상태 표시줄 항목입니다. CMake Tools 항목 근처(왼쪽)에 둡니다. */
    private _item: vscode.StatusBarItem = vscode.window.createStatusBarItem('launchArgs.summary', vscode.StatusBarAlignment.Left, 0);
    /** @brief 컨트롤러 구독입니다. */
    private _subscription: vscode.Disposable;

    /**
     * @param controller `LaunchArgumentController` 입니다.
     * @param viewId 누르면 여는 웹뷰 뷰의 id 입니다(VS Code 가 뷰마다 `<id>.focus` 명령을 만든다).
     */
    constructor(controller: LaunchArgumentController, viewId: string) {
        this._controller = controller;
        this._item.name = 'Launch Args';
        this._item.command = `${viewId}.focus`;
        this._subscription = controller.onDidChangeView(() => this.refresh());
        this.refresh();
        this._item.show();
    }

    /** @brief 지금 명령줄로 글 · 도움말 · 경고 색을 고칩니다. */
    refresh(): void {
        const summary = this._controller.makeCommandLineSummary();
        const environmentText = summary.environmentCount > 0 ? ` · 환경 ${summary.environmentCount}` : '';
        this._item.text = summary.argumentCount > 0 || summary.environmentCount > 0
            ? `$(symbol-parameter) 인자 ${summary.argumentCount}${environmentText}`
            : '$(symbol-parameter) 인자 없음';
        this._item.backgroundColor = summary.issueCount > 0 ? new vscode.ThemeColor('statusBarItem.warningBackground') : undefined;

        const tooltip = new vscode.MarkdownString(undefined, true);
        tooltip.appendMarkdown('**Launch Args** — CMake Tools 디버그 · 실행과 `launchArgs` 를 적은 launch.json 구성에 넘기는 인자\n\n');
        if (summary.shellText !== '')
            tooltip.appendCodeblock(summary.shellText, 'text');
        else
            tooltip.appendMarkdown('_넘길 인자가 없습니다._\n\n');
        if (summary.issueCount > 0)
            tooltip.appendMarkdown(`\n$(warning) 값이 틀려 뺀 항목 ${summary.issueCount} 개\n\n`);
        tooltip.appendMarkdown('\n누르면 패널을 엽니다.');
        this._item.tooltip = tooltip;
    }

    /** @brief 항목과 구독을 풉니다. */
    dispose(): void {
        this._subscription.dispose();
        this._item.dispose();
    }
}
