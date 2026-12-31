#include "pch.h"

#include "Editor/Shell/Input/EditorAutomationInput.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/Input/EditorFileDrop.h"
#include "Editor/Shell/Input/EditorLayoutStability.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    /** @brief 테스트가 돈다(레이블을 적는다)는 표시와 큐 · 레이블입니다. `EditorAutomationInputSubsystem` 이 든다. */
    struct EditorAutomationInputState
    {
        ENUM()
        enum class EventType : uint8
        {
            MousePosition,
            MouseButton,
            Text,
            Key,
            MouseWheel, ///< 세로 휠 눈금(`_position._y`)
            FrameBreak, ///< 여기까지를 이번 프레임에 넣고 나머지는 다음 프레임에 넣는다
        };

        struct PendingEvent
        {
            string    _text;
            float2    _position{};
            int32     _code{ 0 }; ///< 버튼 번호 · ImGuiKey, 마우스 위치면 뷰포트 id(0 = 알리지 않음)
            EventType _type{ EventType::MousePosition };
            uint8     _bDown{ SW_FALSE };
            uint8     _bFreshClick{ SW_FALSE }; ///< 누름이 앞 클릭과 잇지 않는다 — 지난 클릭 시각을 지운다(끌기의 누름)
        };

        /** @brief 보이는 창 하나의 자리 해시입니다(위치 · 크기 · 도크 노드 · 뷰포트 · 접힘). */
        struct WindowPlace
        {
            uint32 _windowID{ 0 };
            uint64 _hash{ 0 };
        };

        /** @brief 키 · 글 입력을 받을 곳입니다(`EditorAutomationInput::isKeyboardTargetStable`). */
        struct KeyboardTarget
        {
            float2 _position{};
            float2 _size{};
            uint32 _windowID{ 0 };
            uint32 _activeID{ 0 };
            uint32 _navID{ 0 };
            uint32 _popupCount{ 0 };

            bool operator==( const KeyboardTarget& other ) const
            {
                return _position == other._position && _size == other._size && _windowID == other._windowID && _activeID == other._activeID && _navID == other._navID &&
                       _popupCount == other._popupCount;
            }
        };

        /** @brief 한 프레임의 포인터 자리와 그 점의 최상위 창입니다(`evaluateTagHit` 의 재료). 그 프레임이 끝난 뒤, 다음 입력을 넣기 전에 뜬다. */
        struct HitSample
        {
            float2 _mousePosition{};
            uint32 _hoveredWindowID{ 0 };   ///< 0 이면 그 점에서 입력을 받는 창이 없다(모달이 막는다)
            uint32 _frame{ 0 };             ///< 표본이 그린 ImGui 프레임
            uint8  _bMouseDown{ SW_FALSE }; ///< 버튼이 눌린 채였다 — ImGui 는 누른 동안 호버 창을 누른 곳에 묶으므로 판정하지 않는다
            uint8  _bValid{ SW_FALSE };
        };

        vector<PendingEvent>                             _listEvent;
        unordered_map<string, EditorAutomationTags::Tag> _mapMark; ///< 레이블 키 → 마지막 기록(테스트를 끌 때 비운다)
        KeyboardTarget                                   _keyboardTarget{};
        HitSample                                        _hitSample{};
        uint32                                           _keyboardTargetFrame{ 0 };       ///< `_keyboardTarget` 을 뜬 ImGui 프레임
        EditorLayoutStability                            _layoutStability{};              ///< 창 배치 서명(`sampleLayoutSignature`)의 프레임 표본과 기다림 번호(`isLayoutStableAfter`)
        vector<WindowPlace>                              _listWindowPlace;                ///< 바로 앞 표본의 창마다 자리 해시(배치 서명의 재료) — 바뀐 창을 이름으로 알린다
        vector<WindowPlace>                              _listWindowPlaceNext;            ///< 이번 표본을 채우는 버퍼 — 채운 뒤 `_listWindowPlace` 와 맞바꿔 프레임마다 할당하지 않는다
        string                                           _lastLayoutChange;               ///< 서명이 마지막으로 바뀐 까닭(창 이름 · 메인 뷰포트 · 팝업, `describeLastLayoutChange`)
        string                                           _scrollIntoViewKey;              ///< 다음에 기록할 때 잘려 있으면 그린 창을 스크롤해 보이게 할 레이블(`requestScrollIntoView`)
        uint32                                           _keyboardTargetStableStart{ 0 }; ///< 지금 표본과 같은 값이 이어진 첫 프레임
        float2                                           _heldMousePosition{};
        uint32                                           _heldMouseViewportID{ 0 };
        float2                                           _hoverPoint{}; ///< 마지막으로 `Reachable` 로 판정한 점(`moveByOffset` 의 기준)
        uint32                                           _hoverViewportID{ 0 };
        bool                                             _bHovered{ false };   ///< `_hoverPoint` 가 있다
        bool                                             _bHoldMouse{ false }; ///< 누른 채 두는 동안 프레임마다 커서를 이 위치로 다시 넣는다(플랫폼이 실제 커서를 넣어 호버가 풀리지 않게)
        bool                                             _bEnabled{ SW_FALSE };

        /** @brief 닿는다고 판정한 점을 끌기 기준(`EditorAutomationInput::moveByOffset`)으로 남깁니다. */
        void rememberHover( const float2& point, uint32 viewportID )
        {
            _hoverPoint      = point;
            _hoverViewportID = viewportID;
            _bHovered        = true;
        }
    };

    EditorAutomationInputSubsystem::EditorAutomationInputSubsystem()
        : _pState{ make_unique<EditorAutomationInputState>() }
    {
    }

    EditorAutomationInputSubsystem::~EditorAutomationInputSubsystem() = default;

    void EditorAutomationInputSubsystem::resetToFreshEditor()
    {
        _pState = make_unique<EditorAutomationInputState>();
    }

    namespace
    {
        struct EditorAutomationInputInternal
        {
            using State          = EditorAutomationInputState;
            using EventType      = State::EventType;
            using PendingEvent   = State::PendingEvent;
            using WindowPlace    = State::WindowPlace;
            using KeyboardTarget = State::KeyboardTarget;
            using HitSample      = State::HitSample;

            /**
             * @brief 지금 에디터 범위의 입력 상태입니다. 에디터 범위가 없으면 nullptr 입니다.
             * @details 상태의 주인 `EditorAutomationInputSubsystem` 은 내장 서브시스템이라 컨텍스트가 있는 순간부터 있다.
             *          시나리오는 첫 에디터 프레임 앞(런타임 `prepare`)에 `setEnabled( true )` 를 부른다. `SW_EDITOR_SUBSYSTEM` 서브시스템은 첫 프레임 앞의
             *          `syncExtensionRegistrations` 에서야 만들어져 그때 켜는 일이 조용히 사라졌고, 위젯 레이블이 한 번도 기록되지 않았다.
             */
            static State* findState()
            {
                EditorAutomationInputSubsystem* pInput = EditorSubsystem::findInEditorScope<EditorAutomationInputSubsystem>();
                return pInput != nullptr ? &pInput->getState() : nullptr;
            }

            static void push( PendingEvent&& event )
            {
                State* pState = findState();
                if ( pState != nullptr )
                    pState->_listEvent.push_back( std::move( event ) );
            }

            /** @brief 레이블을 기록하는 중이면 상태를, 아니면(꺼짐 · 컨텍스트 없음 · 키 없음) nullptr 를 반환합니다. */
            static State* findRecordingState( const utf8* pKey )
            {
                State* pState = findState();
                return pState != nullptr && pState->_bEnabled && pKey != nullptr ? pState : nullptr;
            }

            /**
             * @brief 클릭이 닿는 점(사각형 가운데)이 그린 창의 보이는 영역 밖이면 true 입니다.
             * @details `IsItemVisible` 은 한 픽셀만 보여도 참이라, 아래 가장자리에 걸친 단추의 가운데가 잘린 곳에 놓여 클릭이 아무 데도 닿지 않았다.
             */
            static bool isClickPointClipped( const EditorAutomationTags::Tag& mark )
            {
                const ImGuiWindow* const pWindow = ImGui::GetCurrentWindow();
                const ImVec2             center{ ( mark._min._x + mark._max._x ) * 0.5f, ( mark._min._y + mark._max._y ) * 0.5f };
                // 메뉴 막대 층(주 메뉴 막대 · 상태줄 항목)은 창 안쪽 영역(`InnerClipRect`, 메뉴 막대 아래) 밖에 그리므로 그 층은 메뉴 막대 사각형으로 본다.
                // 상태줄은 창 안쪽 영역 밖에 그리므로 메뉴 막대 사각형으로 가시성을 판정한다.
                if ( pWindow->DC.NavLayerCurrent == ImGuiNavLayer_Menu )
                    return pWindow->MenuBarRect().Contains( center ) == false;
                if ( pWindow->InnerClipRect.Contains( center ) ) // 표 칸의 ClipRect 가 아니라 창 안쪽 영역 — 모든 칸에 걸친 줄도 맞게 본다
                    return false;
                // 막 열린 하위 메뉴(`BeginMenu` 가 true)는 현재 창을 하위 메뉴로 바꾸지만 마지막 항목은 부모 창의 메뉴 머리다 — 부모 창 안이면 보인다.
                // 열린 하위 메뉴의 머리는 부모 창 영역으로 가시성을 판정한다.
                const bool bOpenedMenuHeader = ( pWindow->Flags & ImGuiWindowFlags_ChildMenu ) != 0 && pWindow->ParentWindow != nullptr;
                return bOpenedMenuHeader == false || pWindow->ParentWindow->InnerClipRect.Contains( center ) == false;
            }

            /** @brief 바로 앞에 그린 위젯(ImGui "last item")의 레이블입니다. */
            static EditorAutomationTags::Tag makeLastItemMark()
            {
                EditorAutomationTags::Tag mark;
                mark._itemID     = ImGui::GetItemID();
                mark._windowID   = ImGui::GetCurrentWindow()->ID;
                mark._viewportID = ImGui::GetWindowViewport() != nullptr ? ImGui::GetWindowViewport()->ID : 0u;
                mark._min        = float2{ ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y };
                mark._max        = float2{ ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y };
                mark._frame      = static_cast<uint32>( ImGui::GetFrameCount() );
                mark._bClipped   = isClickPointClipped( mark );
                return mark;
            }

            static bool isSamePlace( const EditorAutomationTags::Tag& lhs, const EditorAutomationTags::Tag& rhs )
            {
                return lhs._min == rhs._min && lhs._max == rhs._max && lhs._viewportID == rhs._viewportID && lhs._bClipped == rhs._bClipped;
            }

            /**
             * @brief @p mark 를 @p pKey 로 남깁니다. 앞 기록이 바로 앞(또는 같은) 프레임의 같은 자리면 자리 잡은 첫 프레임을 이어받고, 아니면 이 프레임부터 다시 센다.
             * @details 같은 프레임에 같은 키를 다시 남기면(목록이 같은 레이블을 둘 그린다) 마지막 것이 이긴다 — 자리가 다르면 자리 잡지 않은 것으로 센다.
             */
            static void record( State& state, const utf8* pKey, EditorAutomationTags::Tag mark )
            {
                // 레이블은 패널마다 행마다 남겨 수천이 된다 — 키로 한 번 찾는다. 이미 있는 레이블은 키 글을 새로 만들지 않는다(위젯마다 프레임마다 할당이 된다).
                const string_view key{ pKey };
                const auto        it        = ContainerUtil::find( state._mapMark, key );
                const bool        bExisting = it != state._mapMark.end();
                // 목록이 항목마다 같은 이름을 적으면 그 프레임의 첫 항목이 남는다. 뒤 항목이 덮으면 표식이 프레임 안에서 자리를 옮겨
                // 자리 잡기가 영영 시작되지 않고(isSamePlace 가 늘 거짓) 스크롤도 마지막 항목을 쫓았다(editor.catalog_curve_graph 의 곡선 미리보기).
                if ( bExisting && it->second._frame == mark._frame )
                    return;
                // 입력 단계가 기다리는 레이블이 잘려 있으면 그린 창(지금 창)을 스크롤한다 — 사람처럼 보이게 한 뒤 누른다. 다음 프레임에 자리가 바뀌어 자리 잡기를 다시 센다.
                if ( mark._bClipped && state._scrollIntoViewKey == pKey )
                {
                    ImGui::ScrollToBringRectIntoView( ImGui::GetCurrentWindow(), ImRect( mark._min._x, mark._min._y, mark._max._x, mark._max._y ) );
                    state._scrollIntoViewKey.clear();
                }
                mark._stableStartFrame = mark._frame;
                if ( bExisting == false )
                {
                    state._mapMark.emplace( string{ key }, mark );
                    return;
                }
                const bool bContinued = it->second._frame + 1 >= mark._frame && isSamePlace( it->second, mark );
                if ( bContinued )
                    mark._stableStartFrame = it->second._stableStartFrame;
                it->second = mark;
            }

            /** @brief 키 · 글 입력을 받을 곳의 표본입니다. 둘이 같으면 그 사이 초점이 움직이지 않았다. */
            static KeyboardTarget sampleKeyboardTarget()
            {
                const ImGuiContext& context = *ImGui::GetCurrentContext();
                KeyboardTarget      target;
                if ( context.NavWindow != nullptr )
                {
                    target._windowID = context.NavWindow->ID;
                    target._position = float2{ context.NavWindow->Pos.x, context.NavWindow->Pos.y };
                    target._size     = float2{ context.NavWindow->Size.x, context.NavWindow->Size.y };
                }
                target._activeID   = context.ActiveId;
                target._navID      = context.NavId;
                target._popupCount = static_cast<uint32>( context.OpenPopupStack.Size );
                return target;
            }

            /**
             * @brief 보이는 창의 배치 서명입니다. 둘이 같으면 그 사이 어느 창도 움직이거나 크기가 바뀌거나 도킹이 바뀌지 않았다.
             * @details 창마다의 자리 해시를 @p outListPlace 에 남긴다 — 서명이 바뀌면 앞 표본과 견주어 어느 창이 움직였는지 알린다(자리 잡기 시한 초과의 까닭).
             */
            static uint64 sampleLayoutSignature( vector<WindowPlace>& outListPlace )
            {
                const ImGuiContext& context   = *ImGui::GetCurrentContext();
                const ImVec2        mainSize  = ImGui::GetMainViewport()->Size;
                uint64              signature = Hash::compute<HashAlgorithm::Local>( mainSize.x, mainSize.y, context.OpenPopupStack.Size );
                outListPlace.clear();
                for ( const ImGuiWindow* pWindow : context.Windows )
                {
                    if ( pWindow->WasActive == false || pWindow->Hidden )
                        continue;
                    const uint64 place = Hash::compute<HashAlgorithm::Local>( pWindow->ID, pWindow->Pos.x, pWindow->Pos.y, pWindow->Size.x, pWindow->Size.y, pWindow->DockId, pWindow->ViewportId, pWindow->Collapsed );
                    outListPlace.push_back( WindowPlace{ pWindow->ID, place } );
                    signature = Hash::compute<HashAlgorithm::Local>( signature, place );
                }
                return signature;
            }

            /** @brief 앞 표본(@p listBefore)에서 지금(@p listAfter)으로 바뀐 첫 창의 이름입니다. 창이 그대로면 메인 뷰포트 크기 · 팝업 수가 바뀐 것이다. */
            static string describeLayoutChange( const vector<WindowPlace>& listBefore, const vector<WindowPlace>& listAfter )
            {
                for ( const WindowPlace& after : listAfter )
                {
                    const WindowPlace* pBefore = VectorUtil::findBy<&WindowPlace::_windowID>( listBefore, after._windowID );
                    if ( pBefore != nullptr && pBefore->_hash == after._hash )
                        continue;
                    const ImGuiWindow*                       pWindow = ImGui::FindWindowByID( after._windowID );
                    StringBuilder<constant::buffer::kMax256> changeBuilder;
                    changeBuilder.appendFormat( "%#%#", pWindow != nullptr ? pWindow->Name : "?", pBefore == nullptr ? " appeared" : " moved or resized" );
                    return changeBuilder.toString();
                }
                for ( const WindowPlace& before : listBefore )
                {
                    if ( VectorUtil::findBy<&WindowPlace::_windowID>( listAfter, before._windowID ) != nullptr )
                        continue;
                    const ImGuiWindow*                       pWindow = ImGui::FindWindowByID( before._windowID );
                    StringBuilder<constant::buffer::kMax256> changeBuilder;
                    changeBuilder.appendFormat( "%# disappeared", pWindow != nullptr ? pWindow->Name : "?" );
                    return changeBuilder.toString();
                }
                return "the main viewport size or the open popup count changed";
            }

            /**
             * @brief @p pHit(그 점의 최상위 창)가 @p mark 의 주인이면 true 입니다 — 레이블을 그린 창, 그 조상(제목 표시줄 · 도크 탭 · 열린 메뉴 머리), 레이블 사각형 안에 든 자식 창.
             * @details 자식 창 · 팝업 · 도킹된 창은 `ParentWindow` 로 부모를 잇는다. 레이블을 그린 창의 자손인데 레이블 안에 들지 않은 창(같은 창 위의 오버레이 툴바, 그 창이 연 팝업)은 덮은 것이다.
             */
            static bool isMarkOwner( const ImGuiWindow& hit, const ImGuiWindow& markWindow, const EditorAutomationTags::Tag& mark )
            {
                for ( const ImGuiWindow* pAncestor = &markWindow; pAncestor != nullptr; pAncestor = pAncestor->ParentWindow )
                {
                    if ( pAncestor == &hit )
                        return true;
                }
                constexpr float32 kTolerance = 1.0f; ///< 픽셀. 자식 창 사각형과 그 항목 사각형이 반올림으로 어긋난다
                const ImRect      markRect( mark._min._x - kTolerance, mark._min._y - kTolerance, mark._max._x + kTolerance, mark._max._y + kTolerance );
                bool              bInsideMark = false;
                for ( const ImGuiWindow* pWindow = &hit; pWindow != nullptr; pWindow = pWindow->ParentWindow )
                {
                    if ( pWindow == &markWindow )
                        return bInsideMark;
                    bInsideMark = bInsideMark || markRect.Contains( pWindow->Rect() );
                }
                return false;
            }

            /** @brief 테스트가 끝난 포인터를 두는 화면 밖 자리입니다(`moveMouseAway`). */
            static constexpr float32 kMouseAwayPosition = -10000.0f;

            /** @brief 레이블의 @p anchor 위치(0..1)입니다. */
            static float2 computeHoverPoint( const EditorAutomationTags::Tag& mark, const float2& anchor )
            {
                return float2{ mark._min._x + ( mark._max._x - mark._min._x ) * anchor._x, mark._min._y + ( mark._max._y - mark._min._y ) * anchor._y };
            }

            /** @brief 두 점이 같은 픽셀이면 true 입니다. ImGui 는 마우스 좌표를 정수로 내린다. */
            static bool isSamePixel( const float2& lhs, const float2& rhs )
            {
                constexpr float32 kHoverTolerance = 1.0f;
                return MathUtil::abs( lhs._x - rhs._x ) <= kHoverTolerance && MathUtil::abs( lhs._y - rhs._y ) <= kHoverTolerance;
            }

            /**
             * @brief 포인터가 @p mark 의 @p anchor 자리에 있던 프레임에 그 점의 최상위 창이 레이블 주인인지 판정합니다(`EditorAutomationInput::hoverMark` 의 판정).
             * @details 지금 포인터(이번 프레임)와 표본(바로 앞 프레임이 끝난 뒤) 둘 다 그 점이어야 판정한다 — 표본의 창은 그 포인터로 정한 것이다.
             */
            static EditorTagHit evaluateTagHit( const State& state, const EditorAutomationTags::Tag& mark, const float2& anchor, string& outCoverName )
            {
                const HitSample& sample    = state._hitSample;
                const float2     target    = computeHoverPoint( mark, anchor );
                const ImVec2     mouse     = ImGui::GetIO().MousePos;
                const bool       bFresh    = sample._bValid != SW_FALSE && EditorWidgets::isCurrentOrPreviousFrame( static_cast<int32>( sample._frame ) );
                const bool       bOnTarget = isSamePixel( float2{ mouse.x, mouse.y }, target ) && isSamePixel( sample._mousePosition, target );
                if ( bFresh == false || bOnTarget == false )
                    return EditorTagHit::Pending;
                if ( sample._bMouseDown != SW_FALSE )
                    return EditorTagHit::Reachable; // 누른 동안은 ImGui 가 호버 창을 누른 곳에 묶는다 — 이 점의 창을 말하지 않는다(누른 채 다른 버튼을 누르는 단계)
                const ImGuiWindow* pMarkWindow = ImGui::FindWindowByID( mark._windowID );
                const ImGuiWindow* pHit        = sample._hoveredWindowID != 0 ? ImGui::FindWindowByID( sample._hoveredWindowID ) : nullptr;
                if ( pMarkWindow == nullptr )
                    return EditorTagHit::Pending; // 레이블을 그린 창이 없어졌다 — 다음 기록을 기다린다
                if ( pHit == nullptr )
                {
                    outCoverName = "(no window takes input there - a modal popup blocks it)";
                    return EditorTagHit::Covered;
                }
                if ( isMarkOwner( *pHit, *pMarkWindow, mark ) )
                    return EditorTagHit::Reachable;
                outCoverName = pHit->Name != nullptr ? pHit->Name : "?";
                return EditorTagHit::Covered;
            }

            /** @brief 큐 앞에서 다음 프레임 경계(`FrameBreak`)까지를 ImGuiIO 에 넣고 큐에서 뺍니다. 경계 뒤의 이벤트는 남아 다음 프레임에 들어간다. */
            static void deliverUntilFrameBreak( vector<PendingEvent>& listEvent )
            {
                ImGuiIO& io            = ImGui::GetIO();
                size_t   consumedCount = 0;
                for ( const PendingEvent& event : listEvent )
                {
                    ++consumedCount;
                    if ( event._type == EventType::FrameBreak )
                        break;
                    switch ( event._type )
                    {
                        case EventType::MousePosition:
                        {
                            io.AddMousePosEvent( event._position._x, event._position._y );
                            // 떠 있는 창(자기 플랫폼 창)은 플랫폼이 실제 커서로 고른 뷰포트로 호버가 갈린다 — 위젯의 뷰포트를 뒤에 넣어 이긴다.
                            if ( event._code != 0 )
                                io.AddMouseViewportEvent( static_cast<ImGuiID>( event._code ) );
                            break;
                        }
                        case EventType::MouseButton:
                        {
                            // 끌기의 누름은 앞 클릭과 잇지 않는다 — 같은 자리를 더블클릭 시간 안에 다시 누르면 ImGui 가 더블클릭으로 보아 끌기 칸이 글 입력으로 바뀌어
                            // 단계 사이 벽시계 간격이 결과를 바꿨다(editor.inspector_undo_scale). 더블클릭은 `EditorClick count="2"` 로 적는다(Playwright clickCount).
                            const bool bFreshPress  = event._bDown != SW_FALSE && event._bFreshClick != SW_FALSE;
                            const bool bMouseButton = 0 <= event._code && event._code < ImGuiMouseButton_COUNT;
                            if ( bFreshPress && bMouseButton )
                                io.MouseClickedTime[event._code] = -FLT_MAX;
                            io.AddMouseButtonEvent( event._code, event._bDown != SW_FALSE );
                            break;
                        }
                        case EventType::Text:
                        {
                            io.AddInputCharactersUTF8( event._text.c_str() );
                            break;
                        }
                        case EventType::Key:
                        {
                            io.AddKeyEvent( static_cast<ImGuiKey>( event._code ), event._bDown != SW_FALSE );
                            break;
                        }
                        case EventType::MouseWheel:
                        {
                            io.AddMouseWheelEvent( 0.0f, event._position._y );
                            break;
                        }
                        case EventType::FrameBreak:
                        {
                            break;
                        }
                    }
                }
                listEvent.erase( listEvent.begin(), listEvent.begin() + static_cast<ptrdiff_t>( consumedCount ) );
            }
        };
    } // namespace

    void EditorAutomationTags::record( const utf8* pKey )
    {
        EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findRecordingState( pKey );
        if ( pState != nullptr )
            EditorAutomationInputInternal::record( *pState, pKey, EditorAutomationInputInternal::makeLastItemMark() );
    }

    void EditorAutomationTags::recordInputFrame( const utf8* pKey )
    {
        EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findRecordingState( pKey );
        if ( pState == nullptr )
            return;
        // 레이블 글까지 한 위젯으로 잡힌 사각형에서 입력 칸만 남긴다. 레이블이 창 밖으로 길게 나가도 가운데가 칸 위에 있게 한다.
        Tag           mark       = EditorAutomationInputInternal::makeLastItemMark();
        const float32 frameRight = mark._min._x + ImGui::CalcItemWidth();
        mark._max._x             = MathUtil::min( mark._max._x, frameRight );
        EditorAutomationInputInternal::record( *pState, pKey, mark );
    }

    void EditorAutomationTags::recordRect( const utf8* pKey, const float2& min, const float2& max )
    {
        EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findRecordingState( pKey );
        if ( pState == nullptr )
            return;
        Tag mark;
        mark._windowID   = ImGui::GetCurrentWindow()->ID;
        mark._viewportID = ImGui::GetWindowViewport() != nullptr ? ImGui::GetWindowViewport()->ID : 0u;
        mark._min        = min;
        mark._max        = max;
        mark._frame      = static_cast<uint32>( ImGui::GetFrameCount() );
        EditorAutomationInputInternal::record( *pState, pKey, mark );
    }

    void EditorAutomationTags::requestScrollIntoView( string_view key )
    {
        EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findState();
        if ( pState != nullptr )
            pState->_scrollIntoViewKey = string( key );
    }

    bool EditorAutomationTags::tryGet( string_view key, Tag& outMark )
    {
        const EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findState();
        if ( pState == nullptr )
            return false;
        const uint32 frame = static_cast<uint32>( ImGui::GetFrameCount() );
        const auto   it    = ContainerUtil::find( pState->_mapMark, key );
        if ( it == pState->_mapMark.end() || it->second._frame + 1 < frame )
            return false;
        outMark = it->second;
        return true;
    }

    bool EditorAutomationTags::setEnabled( bool bEnabled )
    {
        EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findState();
        if ( pState == nullptr )
            return false; // 에디터 범위가 없다 — 기록할 곳이 없으니 켠 척하지 않고 알린다
        pState->_bEnabled = bEnabled;
        if ( bEnabled == false )
        {
            pState->_mapMark.clear();
            pState->_listEvent.clear();
            pState->_bHoldMouse = false;
            pState->_bHovered   = false;
        }
        return true;
    }

    bool EditorAutomationTags::isEnabled()
    {
        const EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findState();
        return pState != nullptr && pState->_bEnabled;
    }

    void EditorAutomationInput::moveMouse( const float2& position, uint32 viewportID )
    {
        EditorAutomationInputInternal::PendingEvent event;
        event._type     = EditorAutomationInputInternal::EventType::MousePosition;
        event._position = position;
        event._code     = static_cast<int32>( viewportID );
        EditorAutomationInputInternal::push( std::move( event ) );
    }

    void EditorAutomationInput::setMouseButton( int32 button, bool bDown, bool bFreshClick )
    {
        EditorAutomationInputInternal::PendingEvent event;
        event._type        = EditorAutomationInputInternal::EventType::MouseButton;
        event._code        = button;
        event._bDown       = bDown ? SW_TRUE : SW_FALSE;
        event._bFreshClick = bFreshClick ? SW_TRUE : SW_FALSE;
        EditorAutomationInputInternal::push( std::move( event ) );
    }

    void EditorAutomationInput::typeText( string_view utf8Text )
    {
        EditorAutomationInputInternal::PendingEvent event;
        event._type = EditorAutomationInputInternal::EventType::Text;
        event._text = string( utf8Text );
        EditorAutomationInputInternal::push( std::move( event ) );
    }

    void EditorAutomationInput::dropFiles( const vector<string>& listPath, const float2& screenPosition )
    {
        EditorFileDrop::postAtScreenPosition( WindowFileDropPhase::Enter, vector<string>{}, screenPosition );
        EditorFileDrop::postAtScreenPosition( WindowFileDropPhase::Drop, listPath, screenPosition );
    }

    void EditorAutomationInput::scrollMouseWheel( float32 notches )
    {
        EditorAutomationInputInternal::PendingEvent event;
        event._type     = EditorAutomationInputInternal::EventType::MouseWheel;
        event._position = float2{ 0.0f, notches };
        EditorAutomationInputInternal::push( std::move( event ) );
    }

    void EditorAutomationInput::waitNextFrame()
    {
        EditorAutomationInputInternal::PendingEvent event;
        event._type = EditorAutomationInputInternal::EventType::FrameBreak;
        EditorAutomationInputInternal::push( std::move( event ) );
    }

    void EditorAutomationInput::setKey( int32 imguiKey, bool bDown )
    {
        EditorAutomationInputInternal::PendingEvent event;
        event._type  = EditorAutomationInputInternal::EventType::Key;
        event._code  = imguiKey;
        event._bDown = bDown ? SW_TRUE : SW_FALSE;
        EditorAutomationInputInternal::push( std::move( event ) );
        // 실제 플랫폼 백엔드와 같이 수정 키는 두 이벤트다 — 왼쪽 키(에디터 입력 맵이 읽는다)와 ImGui 의 수정자 비트(`io.KeyCtrl`, 서드파티 노드 에디터가 읽는다).
        int32 modifierBit = 0;
        if ( imguiKey == ImGuiKey_LeftCtrl )
            modifierBit = ImGuiMod_Ctrl;
        else if ( imguiKey == ImGuiKey_LeftShift )
            modifierBit = ImGuiMod_Shift;
        else if ( imguiKey == ImGuiKey_LeftAlt )
            modifierBit = ImGuiMod_Alt;
        if ( modifierBit != 0 )
        {
            EditorAutomationInputInternal::PendingEvent modifierEvent;
            modifierEvent._type  = EditorAutomationInputInternal::EventType::Key;
            modifierEvent._code  = modifierBit;
            modifierEvent._bDown = bDown ? SW_TRUE : SW_FALSE;
            EditorAutomationInputInternal::push( std::move( modifierEvent ) );
        }
    }

    bool EditorAutomationInput::tryGetKeyByName( string_view name, int32& outImguiKey )
    {
        struct ModifierName
        {
            const utf8* _pName;
            int32       _key;
        };
        constexpr ModifierName kArrModifier[] = {
            { "Ctrl",  ImGuiKey_LeftCtrl},
            {"Shift", ImGuiKey_LeftShift},
            {  "Alt",   ImGuiKey_LeftAlt},
        };
        for ( const ModifierName& modifier : kArrModifier )
        {
            if ( name == modifier._pName )
            {
                outImguiKey = modifier._key;
                return true;
            }
        }
        for ( int32 key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; ++key )
        {
            if ( name == ImGui::GetKeyName( static_cast<ImGuiKey>( key ) ) )
            {
                outImguiKey = key;
                return true;
            }
        }
        return false;
    }

    EditorTagHit EditorAutomationInput::hoverMark( string_view key, const float2& anchor, string& outCoverName )
    {
        using Internal = EditorAutomationInputInternal;
        EditorAutomationTags::Tag mark;
        Internal::State*          pState = Internal::findState();
        if ( pState == nullptr || EditorAutomationTags::tryGet( key, mark ) == false )
            return EditorTagHit::Missing;
        pState->_heldMousePosition   = Internal::computeHoverPoint( mark, anchor );
        pState->_heldMouseViewportID = mark._viewportID;
        pState->_bHoldMouse          = true;

        const EditorTagHit hit = Internal::evaluateTagHit( *pState, mark, anchor, outCoverName );
        if ( hit == EditorTagHit::Reachable )
            pState->rememberHover( Internal::computeHoverPoint( mark, anchor ), mark._viewportID );
        return hit;
    }

    EditorTagHit EditorAutomationInput::pressMark( string_view key, const float2& anchor, int32 button, string& outCoverName, bool bFreshClick )
    {
        using Internal = EditorAutomationInputInternal;
        EditorAutomationTags::Tag mark;
        Internal::State*          pState = Internal::findState();
        if ( pState == nullptr || EditorAutomationTags::tryGet( key, mark ) == false )
            return EditorTagHit::Missing;
        const EditorTagHit hit = Internal::evaluateTagHit( *pState, mark, anchor, outCoverName );
        if ( hit != EditorTagHit::Reachable )
            return hit;
        pState->rememberHover( Internal::computeHoverPoint( mark, anchor ), mark._viewportID );
        moveMouse( pState->_hoverPoint, pState->_hoverViewportID );
        setMouseButton( button, true, bFreshClick );
        return hit;
    }

    bool EditorAutomationInput::releaseTag( string_view key, const float2& anchor, int32 button )
    {
        EditorAutomationTags::Tag mark;
        const bool                bDrawn = EditorAutomationTags::tryGet( key, mark );
        if ( bDrawn )
            moveMouse( EditorAutomationInputInternal::computeHoverPoint( mark, anchor ), mark._viewportID );
        setMouseButton( button, false );
        return bDrawn;
    }

    bool EditorAutomationInput::moveByOffset( const float2& offset )
    {
        const EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findState();
        if ( pState == nullptr || pState->_bHovered == false )
            return false;
        moveMouse( float2{ pState->_hoverPoint._x + offset._x, pState->_hoverPoint._y + offset._y }, pState->_hoverViewportID );
        return true;
    }

    void EditorAutomationInput::moveMouseAway()
    {
        EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findState();
        if ( pState != nullptr )
            pState->_bHovered = false;
        releaseMouseHold();
        moveMouse( float2{ EditorAutomationInputInternal::kMouseAwayPosition, EditorAutomationInputInternal::kMouseAwayPosition } );
    }

    bool EditorAutomationInput::hasPendingEvents()
    {
        const EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findState();
        return pState != nullptr && pState->_listEvent.empty() == false;
    }

    bool EditorAutomationInput::isKeyboardTargetStable()
    {
        const EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findState();
        if ( pState == nullptr )
            return false;
        // 표본이 방금 닫은 프레임 것이어야 한다(프레임 안에서 물으면 바로 앞 프레임) — 오래된 표본(기록을 다시 켰다)은 지금 초점을 말하지 않는다.
        const bool bFresh = EditorWidgets::isCurrentOrPreviousFrame( static_cast<int32>( pState->_keyboardTargetFrame ) );
        return bFresh && pState->_keyboardTargetFrame > pState->_keyboardTargetStableStart;
    }

    uint32 EditorAutomationInput::beginStabilityWait()
    {
        EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findState();
        return pState != nullptr ? pState->_layoutStability.beginWait() : 0;
    }

    uint32 EditorAutomationInput::getStabilityWaitSerial()
    {
        const EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findState();
        return pState != nullptr ? pState->_layoutStability.getWaitSerial() : 0;
    }

    bool EditorAutomationInput::isLayoutStableAfter( uint32 waitSerial )
    {
        const EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findState();
        return pState != nullptr && pState->_layoutStability.isStableAfter( waitSerial );
    }

    string EditorAutomationInput::describeLastLayoutChange()
    {
        const EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findState();
        return pState != nullptr ? pState->_lastLayoutChange : string{};
    }

    void EditorAutomationInput::releaseMouseHold()
    {
        EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findState();
        if ( pState != nullptr )
            pState->_bHoldMouse = false;
    }

    void EditorAutomationInput::flushIntoImGui()
    {
        EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findState();
        if ( pState == nullptr )
            return;
        EditorAutomationInputInternal::State&                state     = *pState;
        vector<EditorAutomationInputInternal::PendingEvent>& listEvent = state._listEvent;
        if ( state._bEnabled )
        {
            // 바로 앞 프레임의 포인터 자리와 그 점의 최상위 창이다(그 프레임의 NewFrame 이 같은 포인터로 정했다) — 이번 입력을 넣기 전에 뜬다.
            const ImGuiContext& imguiContext = *ImGui::GetCurrentContext();
            const ImGuiIO&      imguiIO      = ImGui::GetIO();
            bool                bMouseDown   = false;
            for ( const bool bDown : imguiIO.MouseDown )
            {
                bMouseDown = bMouseDown || bDown;
            }
            state._hitSample = EditorAutomationInputInternal::HitSample{
                float2{ imguiIO.MousePos.x, imguiIO.MousePos.y },
                imguiContext.HoveredWindow != nullptr ? imguiContext.HoveredWindow->ID : 0u, static_cast<uint32>( ImGui::GetFrameCount() ),
                static_cast<uint8>( bMouseDown ), static_cast<uint8>( ImGui::IsMousePosValid() )
            };
        }
        if ( state._bHoldMouse )
        {
            ImGuiIO& io = ImGui::GetIO();
            io.AddMousePosEvent( state._heldMousePosition._x, state._heldMousePosition._y );
            if ( state._heldMouseViewportID != 0 )
                io.AddMouseViewportEvent( static_cast<ImGuiID>( state._heldMouseViewportID ) );
        }
        if ( listEvent.empty() == false )
            EditorAutomationInputInternal::deliverUntilFrameBreak( listEvent );
        // 이번에 여는 프레임에 지금 기다림 번호를 찍는다 — 큐가 비었을 때만이다(`EditorLayoutStability::openFrame`). 그 배치는 프레임을 닫은 뒤에 뜬다(`sampleClosedFrame`).
        if ( state._bEnabled )
            state._layoutStability.openFrame( listEvent.empty() );
    }

    void EditorAutomationInput::sampleClosedFrame()
    {
        EditorAutomationInputInternal::State* pState = EditorAutomationInputInternal::findState();
        if ( pState == nullptr || pState->_bEnabled == false )
            return;
        // 닫은 프레임 끝의 초점이다. 바로 앞 프레임과 같으면 자리 잡은 첫 프레임을 이어받는다. 배치 표본과 같이 닫은 자리에서 뜬다 —
        // 다음 프레임을 열 때 뜨면 이 호스트 프레임 끝의 키 · 글 단계가 한 프레임 묵은 초점을 보아, 방금 들어간 입력이 초점을 옮긴 프레임을 보지 못했다.
        const EditorAutomationInputInternal::KeyboardTarget target     = EditorAutomationInputInternal::sampleKeyboardTarget();
        const uint32                                        frame      = static_cast<uint32>( ImGui::GetFrameCount() );
        const bool                                          bContinued = EditorWidgets::isCurrentOrPreviousFrame( static_cast<int32>( pState->_keyboardTargetFrame ) ) && pState->_keyboardTarget == target;
        if ( bContinued == false )
            pState->_keyboardTargetStableStart = frame;
        pState->_keyboardTarget      = target;
        pState->_keyboardTargetFrame = frame;

        const uint64 signature = EditorAutomationInputInternal::sampleLayoutSignature( pState->_listWindowPlaceNext );
        if ( pState->_layoutStability.closeFrame( frame, signature ) )
            pState->_lastLayoutChange = EditorAutomationInputInternal::describeLayoutChange( pState->_listWindowPlace, pState->_listWindowPlaceNext );
        pState->_listWindowPlace.swap( pState->_listWindowPlaceNext );
    }

    SW_EDITOR_SUBSYSTEM( EditorAutomationInputSubsystem );
} // namespace sw::editor

#include "EditorAutomationInput.cpp.gen.inl"
