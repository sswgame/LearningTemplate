/**
 * @file EditorShortcutMap.h
 * @brief 에디터 단축키의 Model — 에디터 입력 맵의 소유 · 명령 등록 줄과 코드 액션에서 다시 만들기 · 포커스 레이어 · 갱신 · 발화 판정 · 사용자 재배치입니다. ImGui 를 모릅니다.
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

#include "Editor/Shell/Input/Model/EditorInputAction.h"

#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/RawInputEvent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class InputSubsystem;
} // namespace sw

namespace sw::editor
{
    /**
     * @struct EditorPointerState
     * @brief 이번 프레임의 포인터 · 수정 키 상태입니다(캔버스 · 뷰포트 도구가 읽는다). 어댑터(`EditorInputGUI::getPointerState`)가 한 곳에서 채워 패널이 `ImGuiIO` 를 직접 읽지 않는다.
     * @details 클릭 · 끌기 구분(`_arrClickedWithoutDrag` · `_arrDragging`)은 입력 맵의 `dragThreshold` 하나로 판정한다(R1 · R7).
     *          ImGui 없는 값이라 어댑터 헤더가 아니라 입력 Model 에 둔다. Game 창 ViewModel 이 떼어 낸 창의 포인터를 게임 입력으로 넘길 때 어댑터를 보지 않게 한다.
     */
    struct EditorPointerState
    {
        static constexpr size_t kButtonCount = kEnumCount<MouseButton>;

        float2      _position{};                        ///< 화면 좌표(ImGui 주 뷰포트 기준)
        float2      _delta{};                           ///< 이번 프레임 이동
        float32     _wheel{ 0.0f };                     ///< 세로 휠(한 칸 = 1)
        float32     _wheelHorizontal{ 0.0f };           ///< 가로 휠
        ModifierKey _modifierMask{ ModifierKey::None }; ///< `ModifierKey` 비트(Ctrl · Shift · Alt · Super)
        bool        _arrDown[kButtonCount]{};
        bool        _arrPressed[kButtonCount]{};            ///< 이번 프레임에 눌렸다
        bool        _arrReleased[kButtonCount]{};           ///< 이번 프레임에 뗐다
        bool        _arrDragging[kButtonCount]{};           ///< 누른 채 끌기 문턱을 넘었다
        bool        _arrClickedWithoutDrag[kButtonCount]{}; ///< 이번 프레임에 문턱 안에서 뗐다(클릭: 메뉴 · 선택)
        float2      _arrDragDelta[kButtonCount]{};          ///< 누른 자리에서 지금까지의 끌기

        bool isDown( MouseButton button ) const { return _arrDown[static_cast<size_t>( button )]; }
        bool wasPressed( MouseButton button ) const { return _arrPressed[static_cast<size_t>( button )]; }
        bool wasReleased( MouseButton button ) const { return _arrReleased[static_cast<size_t>( button )]; }
        bool isDragging( MouseButton button ) const { return _arrDragging[static_cast<size_t>( button )]; }
        bool wasClickedWithoutDrag( MouseButton button ) const { return _arrClickedWithoutDrag[static_cast<size_t>( button )]; }
        bool hasModifier( ModifierKey modifierBit ) const { return EnumUtil::hasAnyFlag( _modifierMask, modifierBit ); }
    };

    struct EditorCommandDesc;
    struct EditorKeyScope;
    enum class EditorKeyScopeType : uint8;

    /**
     * @class EditorShortcutMap
     * @brief 에디터 입력 맵과 그 판정입니다. 파일 머리말 참고.
     * @details 기본 키는 명령의 등록 줄(`EditorCommandInfo::withKey`)과 코드 액션의 열거자(`EditorInputActionInfo`)에 있고 맵은 그 둘에서 짓는다 — 데이터 파일이 없어 어긋날 짝이 없다.
     *          레이어는 키 범위(`EditorKeyScope`)마다 하나다: 전역은 늘 켜져 있고, 패널 범위는 그 패널 창이 포커스일 때만(`setFocusedPanel`), 모드 범위는 씬 뷰가 포커스이고 그 모드가 활성일 때만(`setToolMode`) 켜진다.
     *          같은 누름으로 여러 범위의 액션이 함께 발화하면 가장 좁은 범위(모드 → 포커스 패널 → 전역)만 실행한다(`collectTriggeredCommands`).
     */
    REFLECT( DevReflect )
    class SW_EDITOR_API EditorShortcutMap
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 사용자 재배치 파일 이름입니다(에디터 상태 폴더 — `State/Editor`). 형식은 디버그 키 · 게임 재배치와 같은 `<UserBindings>` 다(`InputRemapSerializer`). */
        static constexpr const utf8* kUserBindingsFileName = "editorbindings.xml";

        EditorShortcutMap();

        /** @brief 맵을 @p input 에 붙입니다. 액션은 명령을 등록한 뒤 `rebuild` 가 채운다. */
        void connect( InputSubsystem& input );
        /** @brief 맵을 입력 매니저에서 끊습니다(끊긴 맵의 `update` 는 아무것도 하지 않는다). */
        void disconnect();
        /**
         * @brief 명령 @p listCommand 와 코드 액션의 기본 키로 맵을 다시 짓고 사용자 재배치를 입힙니다. 명령 등록부가 바뀔 때마다 부릅니다(`EditorCommandGUI::registerDefaults`).
         * @details 같은 범위 안에서 기본 키가 겹치면 오류를 남긴다(한 번 눌러 두 일이 돈다 — 단위 테스트가 먼저 잡는다).
         */
        void rebuild( const vector<EditorCommandDesc>& listCommand );
        /**
         * @brief 명령 @p listCommand 와 코드 액션의 기본 키만 든 정의를 만듭니다(사용자 재배치 없음).
         * @details 기본 키가 없어도 키를 지정할 수 있는 명령(`EditorCommandDesc::canHaveShortcut`)은 빈 키 자리(`Key::Unknown`) 하나를 받는다 — 단축키 창이 그 자리에 키를 넣는다. 빈 자리는 눌리지 않는다.
         */
        [[nodiscard]] static InputMapDef makeDefaultMapDef( const vector<EditorCommandDesc>& listCommand );
        /** @brief 포커스 패널 @p panelID(비면 없음)의 레이어만 켭니다. 그 패널에 레이어가 없으면 패널 레이어를 모두 끈다. 바뀌었을 때만 레이어를 건드립니다. */
        void setFocusedPanel( string_view panelID );
        /** @brief 씬 뷰의 활성 모드를 @p modeID 로 알립니다. 씬 뷰가 포커스인 동안 그 모드의 레이어만 켭니다(그 모드에 키가 없으면 모드 레이어를 모두 끈다). 바뀌었을 때만 레이어를 건드립니다. */
        void setToolMode( string_view modeID );
        /** @brief 여러 창에 놓이는 위젯(노드 그래프 캔버스)이 제 범위 @p scope 를 방금 쓰던 범위로 적습니다. 그 위젯이 포커스인 동안 프레임마다 부릅니다(`getRecentPanelLayer`). */
        void recordRecentScope( const EditorKeyScope& scope );
        /**
         * @brief 마지막으로 포커스를 받은, 제 키가 있는 패널(또는 `recordRecentScope` 로 적은 범위)의 레이어 이름입니다(없으면 빈 이름).
         * @details 단축키 창이 포커스를 가져간 뒤에도 방금 쓰던 창의 키를 맨 위에 보이는 데 쓴다.
         */
        const hashed_string& getRecentPanelLayer() const { return _recentPanelLayer; }
        /** @brief 맵을 한 프레임 갱신합니다(입력 매니저의 `beginFrame` 뒤). */
        void update( float32 deltaSeconds );
        /** @brief 지금 켠 모드 레이어의 이름입니다(씬 뷰가 포커스가 아니거나 그 모드에 키가 없으면 빈 이름). */
        const hashed_string& getToolModeLayer() const { return _toolModeLayer; }
        /**
         * @brief 이번 프레임에 발화한 액션의 명령 id 를 @p outListCommandID 에 담습니다. 가장 좁은 범위의 명령만 담는다(활성 모드 → 포커스 창 → 전역).
         * @details 한 액션이 여러 레이어에 바인딩을 가질 수 있다(Delete 가 계층 창 · 씬 뷰에 각자) — 켜진 레이어의 바인딩 가운데 가장 좁은 것이 그 명령의 범위다.
         */
        void collectTriggeredCommands( const vector<EditorCommandDesc>& listCommand, vector<string>& outListCommandID ) const;

        /** @brief 액션이 이번 프레임에 발화했으면 true 입니다(막기는 어댑터가 본다). */
        bool wasActionTriggered( EditorInputAction action ) const;
        /** @brief 액션이 눌려 있으면 true 입니다. */
        bool isActionDown( EditorInputAction action ) const;
        /** @brief 몸짓 동안만 켜는 범위를 켜고 끕니다(뷰포트 비행). 그 범위를 쓰는 액션이 하나도 없으면 부른 쪽의 잘못이라 멈춥니다. */
        void setScopeEnabled( const EditorKeyScope& scope, bool bEnabled );

        /** @brief 에디터 입력 맵입니다(값으로 소유 — 늘 있다). */
        InputMap& getInputMap() { return _map; }

        // ------------------------------------------------------------------------------
        // 단축키 글자 · 재배치(단축키 창이 쓴다). 바꾼 것은 곧바로 사용자 재배치 파일에 저장한다
        // ------------------------------------------------------------------------------
        /** @brief 액션의 키보드 바인딩을 메뉴 글자(`Ctrl+Shift+P / Ctrl+Space`)로 만듭니다. 액션이 없거나 빈 이름이면 빈 글입니다. */
        void formatShortcutLabel( string_view action, string& outLabel ) const;
        /** @brief 액션의 첫 키보드 바인딩(빈 키 자리도 된다)을 @p key + @p modifierMask 로 바꿉니다. 같은 레이어의 다른 액션과 겹치면 바꾸지 않고 그 이름을 @p outConflictAction 에 담고 false 입니다. */
        [[nodiscard]] bool rebindShortcut( string_view action, Key key, ModifierKey modifierMask, hashed_string& outConflictAction );
        /** @brief 액션에 지금 키가 하나라도 있으면 true 입니다. 없으면(빈 키 자리) 겹친 상대에게 줄 조합이 없어 `swapShortcut` 을 쓸 수 없다. */
        bool hasShortcut( string_view action ) const;
        /** @brief @p action 을 @p key + @p modifierMask 로 바꾸고, 겹치던 @p otherAction 에는 @p action 의 옛 조합을 줍니다(바꾸기). 저장합니다. @p action 에 지금 키가 없으면 false 입니다. */
        [[nodiscard]] bool swapShortcut( string_view action, string_view otherAction, Key key, ModifierKey modifierMask );
        /** @brief 액션의 바인딩을 기본으로 되돌리고 저장합니다. */
        void resetShortcut( string_view action );
        /** @brief 모든 바인딩을 기본으로 되돌리고 저장합니다(재배치 파일은 지워진다). */
        void resetAllShortcuts();
        /** @brief 액션의 바인딩 하나라도 기본과 다르면 true 입니다(`InputMapDef::isActionRemapped`, 저장하는 액션과 같다). */
        bool isShortcutModified( string_view action ) const;
        /** @brief 기본과 다른 액션 수입니다(감시 값 `Editor.ShortcutOverrideCount`). */
        uint32 countModifiedShortcuts() const;

        /** @brief @p action 의 데이터 이름입니다. */
        static const utf8* getActionName( EditorInputAction action );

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
        /** @brief 액션의 첫 키보드 바인딩 번호를 찾습니다. 없으면 false 입니다. */
        [[nodiscard]] bool tryGetKeyboardBinding( const hashed_string& action, uint32& outBindIndex ) const;
        /** @brief 사용자 재배치 파일을 씁니다. 실패는 경고로 남깁니다. */
        void saveUserBindings() const;
        /** @brief 범위 종류 @p type 의 레이어를 이름 @p name 의 것으로 바꿔 켭니다. 이름이 비었거나 그런 레이어가 없으면 끄기만 합니다. @p inoutLayer 는 지금 켠 레이어다. */
        void switchLayer( EditorKeyScopeType type, string_view name, hashed_string& inoutLayer );
        /** @brief 모드 레이어를 포커스 패널 · 활성 모드에 맞춥니다. */
        void syncToolModeLayer();
        /** @brief 액션 @p action 이 가진 켜진 레이어 가운데 가장 좁은 범위의 순위입니다(모드 2 · 포커스 패널 1 · 그 밖 0). */
        uint32 findScopeRank( const hashed_string& action ) const;

    private:
        InputMap _map;
        PROPERTY( NoSave )
        hashed_string _focusedPanelLayer;                        ///< 지금 켠 패널 레이어(없으면 빈 이름)
        hashed_string _recentPanelLayer;                         ///< 마지막으로 켰던 패널 레이어나 `recordRecentScope` 로 적은 레이어(포커스가 떠나도 남는다)
        hashed_string _toolModeLayer;                            ///< 지금 켠 모드 레이어(없으면 빈 이름)
        string        _focusedPanelID;                           ///<`_focusedPanelLayer` 를 정할 때의 패널 id. 같은 id 가 다시 오면 레이어를 다시 찾지 않는다(레이어 표는 `rebuild` 만 바꾼다)
        string        _toolModeID;                               ///< 씬 뷰의 활성 모드 id. 씬 뷰가 포커스를 잃어도 남는다
        hashed_string _arrActionName[editorinput::kActionCount]; ///< 코드 액션 이름(열거자 차례). 만들 때 한 번 intern 한다 — 이름 풀이 선 뒤라 정적 상수로 둘 수 없다
    };

    /**
     * @class HeldKeyForwarder
     * @brief 에디터 창의 키 사건을 엔진 입력에 넣으면서 "누름을 넣고 아직 뗌을 넣지 않은 키" 를 기억해, 큐가 뗌을 거절하거나 포커스를 잃어도 짝 뗌을 넣게 합니다.
     * @details 주 창(`EditorInputActionSubsystem`)과 떼어 낸 게임 뷰(`GameViewModel`)가 이 형식 하나를 쓴다. ImGui 와 `InputSubsystem` 를 모르는 순수 상태라
     *          실제 OS 창 없이 테스트한다(넣는 쪽은 @c post 콜백).
     */
    REFLECT( DevReflect )
    class HeldKeyForwarder
    {
    public:
        REFLECT_BODY( DevReflect );
        /**
         * @brief 이번 프레임의 사건을 넣습니다. @p bForward 가 거짓(포커스를 잃었거나 패널을 주 창에 되돌림)이면 사건을 버리고 누른 채 남은 키를 모두 뗍니다.
         * @param post `bool( const RawInputEvent& )` — 큐가 차서 못 넣으면 false. 못 넣은 누름은 기억하지 않는다. 못 넣은 뗌은 기억해 다음 프레임 첫머리에 다시 넣는다
         *             (ImGui 는 뗌을 한 번만 알리므로 버리면 엔진 쪽 키가 눌린 채 남는다).
         */
        template <class Post>
        void forward( bool bForward, const vector<RawInputEvent>& listEvent, Post&& post )
        {
            releaseKeys( bForward ? _listRefusedUpKey : _listHeldKey, post );
            if ( bForward == false )
                return;
            for ( const RawInputEvent& event : listEvent )
            {
                const bool bPosted = post( event );
                const Key  key     = event._payload._keyData._key;
                if ( event._type == RawInputEventType::KeyDown && bPosted )
                {
                    // 먼저 지우고 넣어 한 번만 든다(자동 반복 누름이 여럿 와도 뗌은 한 번이다).
                    VectorUtil::removeValue( _listHeldKey, key );
                    VectorUtil::removeValue( _listRefusedUpKey, key );
                    _listHeldKey.push_back( key );
                }
                else if ( event._type == RawInputEventType::KeyUp && bPosted )
                {
                    VectorUtil::removeValue( _listHeldKey, key );
                    VectorUtil::removeValue( _listRefusedUpKey, key );
                }
                else if ( event._type == RawInputEventType::KeyUp && VectorUtil::contains( _listHeldKey, key ) )
                {
                    (void)VectorUtil::addUnique( _listRefusedUpKey, key );
                }
            }
        }

    private:
        /** @brief @p listKey 의 키마다 뗌을 넣습니다. 넣은 키는 두 목록에서 뺀다(큐가 거절한 키는 남는다). */
        template <class Post>
        void releaseKeys( const vector<Key>& listKey, Post& post )
        {
            // 사본이 필요하다 — `listKey` 가 `_listHeldKey` · `_listRefusedUpKey` 자신일 수 있고 아래 반복이 그 목록에서 지운다(검사기는 이 겹침을 보지 못한다).
            // NOLINTNEXTLINE(performance-unnecessary-copy-initialization)
            const vector<Key> listRelease = listKey;
            for ( const Key key : listRelease )
            {
                if ( post( RawInputEvent::makeKeyUp( key ) ) == false )
                    continue;
                VectorUtil::removeValue( _listHeldKey, key );
                VectorUtil::removeValue( _listRefusedUpKey, key );
            }
        }

    private:
        PROPERTY( NoSave )
        vector<Key> _listHeldKey{};
        vector<Key> _listRefusedUpKey{}; ///< 넘기는 중 큐가 뗌을 거절한 키(`_listHeldKey` 의 부분 집합)
    };
} // namespace sw::editor
