/**
 * @file EditorAssetWriteAccess.h
 * @brief 에디터 층에서 콘텐츠를 쓰는 주인이 쓰는 경로(`AssetWriteAccess::toWritablePath`)를 받는 곳입니다.
 * @details 엔진의 허가는 이 형식을 모르고 `KeyIssuer<AssetWriteAccess>` 만 친구로 받는다. 에디터의 어느 클래스가 여는지는 아래 친구 목록이 정한다(`EditorThreadAccess` 와 같은 꼴).
 *          에디터 코드는 모두 `AssetWriter` 를 지난다. 파일을 옮기고 지우는 명령(`EditorAssetFileCommands`)만 묶음 확인을 스스로 하고 직접 연다.
 */
#pragma once
#include "Engine/Data/Content/AssetWriteAccess.h"

namespace sw::editor
{
    class AssetWriter;
    class EditorFileTransaction;
    struct EditorAssetFileCommands;
    struct EditorSaveFileLock;
} // namespace sw::editor

namespace sw
{
    /** @struct EditorAssetWriteAccess @brief 아래 에디터 주인에게만 쓰는 경로를 냅니다. */
    struct EditorAssetWriteAccess : private KeyIssuer<AssetWriteAccess>
    {
    private:
        friend class editor::AssetWriter;
        friend class editor::EditorFileTransaction; // `writeFile` 이 쓰기 문이 열 경로를 백업한다
        friend struct editor::EditorAssetFileCommands;
        friend struct editor::EditorSaveFileLock; // 버전 관리 잠금 흉내 — 내용은 쓰지 않고 읽기 전용 속성만 바꾼다

        [[nodiscard]] static AbsolutePath toWritablePath( const DiskPath& path ) { return issueKey().toWritablePath( path ); }
    };
} // namespace sw
