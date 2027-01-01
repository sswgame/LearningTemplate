/**
 * @file EditorKeyBinding.h
 * @brief 명령 등록 줄(`SW_EDITOR_COMMAND`)과 코드 입력 액션(`EditorInputAction`)이 적는 기본 키와 그 키가 켜지는 범위입니다.
 * @details 기본 키는 명령 · 액션의 선언 옆에 있고 입력 맵(`EditorShortcutMap`)은 그 선언에서 짓는다. 사용자가 바꾼 키만 파일(`State/Editor/editorbindings.xml`)에 남는다.
 *          언리얼 `UI_COMMAND` 의 기본 `FInputChord` 와 `FBindingContext` 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Editor/Base/Workspace/Layout/EditorPanelID.h"

#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/RawInputEvent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw::editor
{
    /** @brief 범위 종류 하나의 입력 맵 레이어 값입니다. */
    struct EditorKeyScopeLayerInfo
    {
        const utf8* _pLayerPrefix{ "" };   ///< 레이어 이름의 앞부분. 뒤에 범위 이름(패널 id)이 붙는다
        int32       _priority{ 0 };        ///< 레이어 우선순위(클수록 먼저)
        bool        _bBlockLower{ false }; ///< 켜진 동안 아래 범위의 키를 막는다
        bool        _bAlwaysOn{ false };   ///< 늘 켜져 있다
    };

    /** @brief 키 범위의 종류입니다. 함께 켜지면 우선순위가 높은 쪽이 이긴다: 비행 → 씬 뷰 모드 → 포커스 패널 → 노드 그래프 → 전역. */
    ENUM( Data = "EditorKeyScopeLayerInfo" )
    enum class EditorKeyScopeType : uint8
    {
        Global         ENUMERATOR( DisplayName = "Any Window", Data = { "Editor.Global", 0, false, true } ),                           ///< 어느 창이 포커스여도 켜져 있다
        NodeGraph      ENUMERATOR( DisplayName = "Node Graph", Data = { "Editor.NodeGraph", 5, false, true } ),                        ///< 노드 캔버스(`EditorNodeGraph`)의 키다. 캔버스는 여러 창에 있어 레이어는 늘 켜 두고 포커스는 캔버스가 본다
        Panel          ENUMERATOR( DisplayName = "Window", Data = { "Editor.Panel.", 10, false, false } ),                             ///< 그 패널의 창이 포커스일 때만 켜진다
        Mode           ENUMERATOR( DisplayName = "Scene View Mode", Data = { "Editor.Mode.", 15, false, false } ),                     ///< 씬 뷰가 포커스이고 그 모드(`SW_EDITOR_TOOL_MODE`)가 활성일 때만 켜진다
        ViewportFlight ENUMERATOR( DisplayName = "Scene View (Right Mouse Held)", Data = { "Editor.Viewport.Fly", 20, true, false } ), ///< 뷰포트에서 오른쪽 단추를 누른 동안만 켜지고 그동안 다른 범위를 막는다
        Count,
    };

    /**
     * @struct EditorKeyScope
     * @brief 키가 켜지는 범위 하나입니다. 범위 하나가 입력 맵의 레이어 하나다(`getLayerName`).
     * @details 같은 범위 안에서 같은 키를 두 번 쓰면 맵을 짓는 자리(`EditorShortcutMap::rebuild`)가 오류를 남기고 단위 테스트가 진다.
     */
    struct EditorKeyScope
    {
        EditorKeyScopeType _type{ EditorKeyScopeType::Global };
        const utf8*        _pName{ "" }; ///< 패널 범위의 패널 id, 모드 범위의 모드 id. 그 밖은 빈 글

        static constexpr EditorKeyScope global() { return EditorKeyScope{ EditorKeyScopeType::Global, "" }; }
        static constexpr EditorKeyScope nodeGraph() { return EditorKeyScope{ EditorKeyScopeType::NodeGraph, "" }; }
        static constexpr EditorKeyScope panel( EditorPanelID panelID ) { return EditorKeyScope{ EditorKeyScopeType::Panel, panelID.c_str() }; }
        /** @brief 씬 뷰 모드 @p pModeID(그 모드 형식의 `kModeID`)가 활성인 동안의 범위입니다. */
        static constexpr EditorKeyScope mode( const utf8* pModeID ) { return EditorKeyScope{ EditorKeyScopeType::Mode, pModeID }; }
        static constexpr EditorKeyScope viewportFlight() { return EditorKeyScope{ EditorKeyScopeType::ViewportFlight, "" }; }

        const EditorKeyScopeLayerInfo& getLayerInfo() const { return EnumNameCache::getEnumData<EditorKeyScopeLayerInfo>( _type ); }
        /** @brief 이 범위의 입력 맵 레이어 이름입니다. */
        string getLayerName() const { return makeLayerName( _type, _pName ); }
        /** @brief 종류 @p type 의 이름 @p name 범위의 레이어 이름입니다(포커스 패널을 id 글로 아는 쪽이 쓴다). */
        static string makeLayerName( EditorKeyScopeType type, string_view name )
        {
            string layerName{ EnumNameCache::getEnumData<EditorKeyScopeLayerInfo>( type )._pLayerPrefix };
            layerName += name;
            return layerName;
        }
    };

    /** @brief 기본 키 하나(키 + 수정 키)입니다. 키가 `Key::Unknown` 이면 빈 칸이다. */
    struct EditorKeyBinding
    {
        Key         _key{ Key::Unknown };
        ModifierKey _modifierMask{ ModifierKey::None };

        constexpr bool isBound() const { return _key != Key::Unknown; }
    };

    /** @brief 명령 · 액션 하나가 가질 수 있는 기본 키 수입니다(언리얼도 명령마다 첫째 · 둘째 키 둘이다). */
    inline constexpr uint32 kEditorKeyBindingCount = 2;
} // namespace sw::editor
