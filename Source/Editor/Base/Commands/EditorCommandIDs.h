/**
 * @file EditorCommandIDs.h
 * @brief C++ 가 이름으로 부르는 에디터 명령 id 상수입니다. 등록하는 쪽과 부르는 쪽이 같은 상수를 써서 오타가 컴파일에서 멈춘다.
 * @details 등록 줄 한 곳에서만 쓰는 id 는 그 줄(`SW_EDITOR_COMMAND`)에 글자로 적는다 — 메뉴 · 단축키도 그 줄에 있어 id 를 다시 적는 곳이 없다. 언리얼 `TCommands<>` 처럼 명령마다 형식을 두지는 않는다 — C++ 에서 이름으로 부르는 자리가 몇 곳뿐이라 상수로 충분하다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw::editor
{
    /** @brief 에디터 명령 id 상수의 주인입니다(형식 이름으로 찾는다 — `EditorCommandIDs::kEditUndo`). */
    struct EditorCommandIDs
    {
        static constexpr const utf8* kEditUndo            = "edit.undo";
        static constexpr const utf8* kEditRedo            = "edit.redo";
        static constexpr const utf8* kBuildCompileGame    = "build.compileGame";
        static constexpr const utf8* kBuildCompileAll     = "build.compileAll";
        static constexpr const utf8* kBuildCancel         = "build.cancel";
        static constexpr const utf8* kPlayStart           = "play.start";
        static constexpr const utf8* kPlaySimulate        = "play.simulate";
        static constexpr const utf8* kPlayPause           = "play.pause";
        static constexpr const utf8* kPlayStep            = "play.step";
        static constexpr const utf8* kPlayStop            = "play.stop";
        static constexpr const utf8* kRenderDocCapture    = "viewport.renderDocCapture";
        static constexpr const utf8* kAssetBrowseTo       = "asset.browseTo";
        static constexpr const utf8* kAssetFindReferences = "asset.findReferences";
        static constexpr const utf8* kSceneNew            = "scene.new";
        static constexpr const utf8* kSceneOpen           = "scene.open";
        static constexpr const utf8* kGameObjectCreate    = "scene.object.create";
    };
} // namespace sw::editor
