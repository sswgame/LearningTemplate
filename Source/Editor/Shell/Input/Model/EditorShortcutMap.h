/**
 * @file EditorShortcutMap.h
 * @brief 에디터 단축키의 Model — 에디터 입력 맵(`editor.input.xml`)의 소유 · 다시 만들기 · 포커스 레이어 · 갱신 · 발화 판정 · 사용자 재배치입니다. ImGui 를 모릅니다.
 *        에디터 창의 키를 엔진 입력에 넘기며 누른 키를 기억하는 `HeldKeyForwarder` 도 여기 둔다(ImGui 키 읽기 `ImGuiKeyForward` 는 Backend 쪽).
 * @details 어댑터(`EditorInputActionSubsystem` — ImGui 키 넘기기 · 키보드 주인 · 글 입력 중 막기 · 메뉴 명령 줄)가 이것을 값으로 들고 UI 프레임 첫머리에 부른다.
 *          언리얼 `FInputBindingManager`(바인딩 · 사용자 재배치)와 `FUICommandList`(발화 → 명령)의 선이다. 단위 테스트는 지역 입력 매니저로 부른다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Base/EditorExtensionRegistration.h"
#include "Editor/Shell/Input/Model/EditorInputAction.h"

#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/RawInputEvent.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class InputSubsystem;
} // namespace sw

namespace sw::editor
{
    /** @brief 포인터 단추입니다(ImGui 단추 번호와 같은 순서). */
    ENUM()
    enum class EditorMouseButton : uint8
    {
        Left = 0,
        Right,
        Middle,
        Back,    ///< 뒤로 단추(X1)
        Forward, ///< 앞으로 단추(X2)
        Count,
    };

    /**
     * @struct EditorPointerState
     * @brief 이번 프레임의 포인터 · 수정 키 상태입니다(캔버스 · 뷰포트 도구가 읽는다). 어댑터(`EditorInputGUI::getPointerState`)가 한 곳에서 채워 패널이 `ImGuiIO` 를 직접 읽지 않는다.
     * @details 클릭 · 끌기 구분(`_clickedWithoutDrags` · `_draggingArray`)은 입력 맵의 `dragThreshold` 하나로 판정한다(R1 · R7).
     *          ImGui 없는 값이라 어댑터 헤더가 아니라 입력 Model 에 둔다. Game 창 ViewModel 이 떼어 낸 창의 포인터를 게임 입력으로 넘길 때 어댑터를 보지 않게 한다.
     */
    struct EditorPointerState
    {
        static constexpr size_t kButtonCount = kEnumCount<EditorMouseButton>;

        float2      _position{};                        ///< 화면 좌표(ImGui 주 뷰포트 기준)
        float2      _delta{};                           ///< 이번 프레임 이동
        float32     _wheel{ 0.0f };                     ///< 세로 휠(한 칸 = 1)
        float32     _wheelHorizontal{ 0.0f };           ///< 가로 휠
        ModifierKey _modifierMask{ ModifierKey::None }; ///< `ModifierKey` 비트(Ctrl · Shift · Alt · Super)
        bool        _downArray[kButtonCount]{};
        bool        _pressedArray[kButtonCount]{};        ///< 이번 프레임에 눌렸다
        bool        _releasedArray[kButtonCount]{};       ///< 이번 프레임에 뗐다
        bool        _doubleClickedArray[kButtonCount]{};  ///< 이번 프레임의 누름이 더블클릭이다
        bool        _draggingArray[kButtonCount]{};       ///< 누른 채 끌기 문턱을 넘었다
        bool        _clickedWithoutDrags[kButtonCount]{}; ///< 이번 프레임에 문턱 안에서 뗐다(클릭: 메뉴 · 선택)
        float2      _dragDeltas[kButtonCount]{};          ///< 누른 자리에서 지금까지의 끌기

        bool isDown( EditorMouseButton button ) const { return _downArray[static_cast<size_t>( button )]; }
        bool wasPressed( EditorMouseButton button ) const { return _pressedArray[static_cast<size_t>( button )]; }
        bool wasReleased( EditorMouseButton button ) const { return _releasedArray[static_cast<size_t>( button )]; }
        bool wasDoubleClicked( EditorMouseButton button ) const { return _doubleClickedArray[static_cast<size_t>( button )]; }
        bool isDragging( EditorMouseButton button ) const { return _draggingArray[static_cast<size_t>( button )]; }
        bool wasClickedWithoutDrag( EditorMouseButton button ) const { return _clickedWithoutDrags[static_cast<size_t>( button )]; }
        bool hasModifier( ModifierKey modifierBit ) const { return EnumUtil::hasAnyFlag( _modifierMask, modifierBit ); }
    };

    struct EditorCommandDesc;

    /**
     * @class EditorShortcutMap
     * @brief 에디터 입력 맵과 그 판정입니다. 파일 머리말 참고.
     * @details 레이어 규칙: `Editor.Global` 은 늘 켜져 있고, `Editor.Panel.<패널 id>` 는 그 패널 창이 포커스일 때만 켜진다(`setFocusedPanel`).
     *          같은 누름으로 포커스 패널 레이어의 액션과 전역 액션이 함께 발화하면 패널 쪽만 실행한다(`collectTriggeredCommands`).
     */
    class SW_EDITOR_API EditorShortcutMap
    {
    public:
        /** @brief 늘 켜진 전역 레이어 이름입니다. */
        static constexpr const utf8* kGlobalLayer = "Editor.Global";
        /** @brief 패널 레이어 이름의 앞부분입니다. 레이어 이름은 이 뒤에 패널 id(`EditorPanelEntry::_id`)를 붙인 것입니다. */
        static constexpr const utf8* kPanelLayerPrefix = "Editor.Panel.";
        /** @brief 사용자 재배치 파일 이름입니다(에디터 상태 폴더 — `State/Editor`). 형식은 디버그 키 · 게임 재배치와 같은 `<UserBindings>` 다(`InputRemapSerializer`). */
        static constexpr const utf8* kUserBindingsFileName = "editorbindings.xml";

        EditorShortcutMap();

        /** @brief 맵을 @p input 에 붙이고 기본 맵 · 사용자 재배치를 읽습니다. 못 읽으면 끊고 false 입니다(단축키 없는 에디터로 서지 않는다). */
        [[nodiscard]] bool connect( InputSubsystem& input );
        /** @brief 맵을 입력 매니저에서 끊습니다(끊긴 맵의 `update` 는 아무것도 하지 않는다). */
        void disconnect();
        /** @brief 포커스 패널 @p panelID(비면 없음)의 레이어만 켭니다. 그 패널에 레이어가 없으면 패널 레이어를 모두 끈다. 바뀌었을 때만 레이어를 건드립니다. */
        void setFocusedPanel( string_view panelID );
        /** @brief 맵을 한 프레임 갱신합니다(입력 매니저의 `beginFrame` 뒤). */
        void update( float32 deltaSeconds );
        /**
         * @brief 이번 프레임에 발화한 액션의 명령 id 를 @p outCommandIDs 에 담습니다. 포커스 패널 레이어의 명령이 있으면 그것만 담는다(포커스 창 → 전역).
         * @details 한 액션이 여러 패널 레이어에 바인딩을 가질 수 있다(Delete 가 계층 창 · 씬 뷰에 각자) — 포커스 레이어의 바인딩이 하나라도 있으면 패널 쪽이다.
         */
        void collectTriggeredCommands( const vector<EditorCommandDesc>& commands, vector<string>& outCommandIDs ) const;

        /**
         * @brief 단축키 데이터와 코드를 맞춰 봅니다. 입력 맵 액션 가운데 명령의 액션도 코드 액션(`editorinput::kActionNames`)도 아닌 것을 @p outUnknownList 에,
         *        코드 액션 가운데 입력 맵에 없는 것을 @p outMissingList 에 담습니다(둘 다 비우고 채운다). 오타 · 지운 명령의 남은 줄은 조용히 없는 단축키가 된다.
         */
        static void collectActionMismatches( const vector<hashed_string>& mapActions, const vector<EditorCommandDesc>& commands, vector<string>& outUnknownList,
                                             vector<string>& outMissingList );

        /** @brief 액션이 이번 프레임에 발화했으면 true 입니다(막기는 어댑터가 본다). */
        bool wasActionTriggered( EditorInputAction action ) const;
        /** @brief 액션이 눌려 있으면 true 입니다. */
        bool isActionDown( EditorInputAction action ) const;
        /** @brief 몸짓 동안만 켜는 모드 레이어를 켜고 끕니다(뷰포트 비행). 맵에 없는 레이어면 부른 쪽의 잘못이라 멈춥니다. */
        void setModeLayerEnabled( string_view layer, bool bEnabled );

        /** @brief 에디터 입력 맵입니다(값으로 소유 — 늘 있다). */
        InputMap&       getInputMap() { return _map; }
        const InputMap& getInputMap() const { return _map; }
        /** @brief 지금 켜진 패널 레이어 이름입니다. 포커스 패널에 레이어가 없으면 빈 이름입니다. */
        const hashed_string& getFocusedPanelLayer() const { return _focusedPanelLayer; }

        // ------------------------------------------------------------------------------
        // 단축키 글자 · 재배치(단축키 창이 쓴다). 바꾼 것은 곧바로 사용자 재배치 파일에 저장한다
        // ------------------------------------------------------------------------------
        /** @brief 액션의 키보드 바인딩을 메뉴 글자(`Ctrl+Shift+P / Ctrl+Space`)로 만듭니다. 액션이 없거나 빈 이름이면 빈 글입니다. */
        void formatShortcutLabel( string_view action, string& outLabel ) const;
        /** @brief 액션의 첫 키보드 바인딩을 @p key + @p modifierMask 로 바꿉니다. 같은 레이어의 다른 액션과 겹치면 바꾸지 않고 그 이름을 @p outConflictAction 에 담고 false 입니다. */
        [[nodiscard]] bool rebindShortcut( string_view action, Key key, ModifierKey modifierMask, hashed_string& outConflictAction );
        /** @brief @p action 을 @p key + @p modifierMask 로 바꾸고, 겹치던 @p otherAction 에는 @p action 의 옛 조합을 줍니다(바꾸기). 저장합니다. */
        [[nodiscard]] bool swapShortcut( string_view action, string_view otherAction, Key key, ModifierKey modifierMask );
        /** @brief 액션의 바인딩을 기본으로 되돌리고 저장합니다. */
        void resetShortcut( string_view action );
        /** @brief 모든 바인딩을 기본으로 되돌리고 저장합니다(재배치 파일은 지워진다). */
        void resetAllShortcuts();
        /** @brief 액션의 바인딩 하나라도 기본과 다르면 true 입니다(`InputMap::isActionRemapped`, 저장하는 액션과 같다). */
        bool isShortcutModified( string_view action ) const;
        /** @brief 기본과 다른 액션 수입니다(감시 값 `Editor.ShortcutOverrideCount`). */
        uint32 countModifiedShortcuts() const;
        /** @brief 사용자 재배치 파일 경로입니다(`State/Editor/editorbindings.xml`). */
        static AbsolutePath getUserBindingsPath();

        /** @brief @p action 의 데이터 이름입니다. */
        static constexpr const utf8* getActionName( EditorInputAction action )
        {
            return editorinput::kActionNames[static_cast<uint32>( action )];
        }

        /** @brief 북마크 칸 @p slot(0 부터)으로 가는 액션입니다. */
        static constexpr EditorInputAction getViewportBookmarkAction( uint32 slot )
        {
            return static_cast<EditorInputAction>( static_cast<uint32>( EditorInputAction::ViewportBookmark1 ) + slot );
        }

        /** @brief 북마크 칸 @p slot(0 부터)에 저장하는 액션입니다. */
        static constexpr EditorInputAction getViewportSetBookmarkAction( uint32 slot )
        {
            return static_cast<EditorInputAction>( static_cast<uint32>( EditorInputAction::ViewportSetBookmark1 ) + slot );
        }

    private:
        /** @brief 기본 맵을 다시 읽고, 같은 레이어 겹침을 검사하고, 사용자 재배치를 입힙니다. 실패하면 false 입니다. */
        [[nodiscard]] bool rebuildMap();
        /** @brief 액션의 첫 키보드 바인딩 번호를 찾습니다. 없으면 false 입니다. */
        [[nodiscard]] bool tryGetKeyboardBinding( const hashed_string& action, uint32& outBindIndex ) const;
        /** @brief 사용자 재배치 파일을 씁니다. 실패는 경고로 남깁니다. */
        void saveUserBindings() const;

    private:
        InputMap      _map;
        hashed_string _focusedPanelLayer;                      ///< 지금 켠 패널 레이어(없으면 빈 이름)
        string        _focusedPanelID;                         ///< `_focusedPanelLayer` 를 정할 때의 패널 id. 같은 id 가 다시 오면 레이어를 다시 찾지 않는다(레이어 표는 `rebuildMap` 만 바꾼다)
        hashed_string _actionNames[editorinput::kActionCount]; ///< 코드 액션 이름(열거자 차례). 만들 때 한 번 intern 한다 — 이름 풀이 선 뒤라 정적 상수로 둘 수 없다
    };

    /**
     * @class HeldKeyForwarder
     * @brief 에디터 창의 키 사건을 엔진 입력에 넣으면서 "누름을 넣고 아직 뗌을 넣지 않은 키" 를 기억해, 큐가 뗌을 거절하거나 포커스를 잃어도 짝 뗌을 넣게 합니다.
     * @details 주 창(`EditorInputActionSubsystem`)과 떼어 낸 게임 뷰(`GameViewModel`)가 이 형식 하나를 쓴다. ImGui 와 `InputSubsystem` 를 모르는 순수 상태라
     *          실제 OS 창 없이 테스트한다(넣는 쪽은 @c post 콜백).
     */
    class HeldKeyForwarder
    {
    public:
        /**
         * @brief 이번 프레임의 사건을 넣습니다. @p bForward 가 거짓(포커스를 잃었거나 패널을 주 창에 되돌림)이면 사건을 버리고 누른 채 남은 키를 모두 뗍니다.
         * @param post `bool( const RawInputEvent& )` — 큐가 차서 못 넣으면 false. 못 넣은 누름은 기억하지 않는다. 못 넣은 뗌은 기억해 다음 프레임 첫머리에 다시 넣는다
         *             (ImGui 는 뗌을 한 번만 알리므로 버리면 엔진 쪽 키가 눌린 채 남는다).
         */
        template <class Post>
        void forward( bool bForward, const vector<RawInputEvent>& events, Post&& post )
        {
            releaseKeys( bForward ? _refusedUpKeys : _heldKeys, post );
            if ( bForward == false )
                return;
            for ( const RawInputEvent& event : events )
            {
                const bool bPosted = post( event );
                const Key  key     = event._payload._keyData._key;
                if ( event._type == RawInputEventType::KeyDown && bPosted )
                {
                    // 먼저 지우고 넣어 한 번만 든다(자동 반복 누름이 여럿 와도 뗌은 한 번이다).
                    VectorUtil::removeValue( _heldKeys, key );
                    VectorUtil::removeValue( _refusedUpKeys, key );
                    _heldKeys.push_back( key );
                }
                else if ( event._type == RawInputEventType::KeyUp && bPosted )
                {
                    VectorUtil::removeValue( _heldKeys, key );
                    VectorUtil::removeValue( _refusedUpKeys, key );
                }
                else if ( event._type == RawInputEventType::KeyUp && VectorUtil::contains( _heldKeys, key ) )
                {
                    (void)VectorUtil::addUnique( _refusedUpKeys, key );
                }
            }
        }

        /** @brief 누름을 넣고 아직 뗌을 넣지 않은 키입니다. */
        [[nodiscard]] const vector<Key>& getHeldKeys() const { return _heldKeys; }

    private:
        /** @brief @p keys 의 키마다 뗌을 넣습니다. 넣은 키는 두 목록에서 뺀다(큐가 거절한 키는 남는다). */
        template <class Post>
        void releaseKeys( const vector<Key>& keys, Post& post )
        {
            // 사본이 필요하다 — `keys` 가 `_heldKeys` · `_refusedUpKeys` 자신일 수 있고 아래 반복이 그 목록에서 지운다(검사기는 이 겹침을 보지 못한다).
            // NOLINTNEXTLINE(performance-unnecessary-copy-initialization)
            const vector<Key> releases = keys;
            for ( const Key key : releases )
            {
                if ( post( RawInputEvent::makeKeyUp( key ) ) == false )
                    continue;
                VectorUtil::removeValue( _heldKeys, key );
                VectorUtil::removeValue( _refusedUpKeys, key );
            }
        }

    private:
        vector<Key> _heldKeys{};
        vector<Key> _refusedUpKeys{}; ///< 넘기는 중 큐가 뗌을 거절한 키(`_heldKeys` 의 부분 집합)
    };
} // namespace sw::editor
