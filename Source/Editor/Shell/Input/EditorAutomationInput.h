/**
 * @file EditorAutomationInput.h
 * @brief 에디터 자체 테스트가 마우스, 키, 글자 입력을 흉내 내는 함수와, 테스트가 누를 위젯의 레이블을 제공합니다.
 * @details 테스트 단계가 이벤트를 큐에 넣으면 다음 프레임의 플랫폼 newFrame 뒤, ImGui::NewFrame 앞에 ImGuiIO 로 넣는다(`flushIntoImGui`).
 *          플랫폼 백엔드가 넣은 실제 커서 위치보다 뒤에 넣으므로 이 입력이 우선한다. 위젯 위치는 패널이 그린 직후 `EditorAutomationTags::record` 로 남긴 레이블에서 읽는다.
 *          테스트가 꺼져 있으면 레이블을 기록하지 않는다.
 *          플랫폼 백엔드는 프레임마다 실제 커서를 다시 넣을 수 있으므로, 누르기, 떼기, 호버는 그 단계마다 레이블 위로 다시 옮긴 뒤 넣는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/EditorSubsystem.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    struct EditorAutomationInputState;

    /**
     * @class EditorLayoutStability
     * @brief 기다림 번호와 프레임마다의 배치 서명 표본입니다(바로 앞 표본 하나만 든다).
     * @details 창 배치가 자리 잡았는지의 판정이다 — 기다림을 시작한 뒤에 연 프레임 둘이 연속으로 같은 배치면 자리 잡았다(`EditorAutomationInput::isLayoutStableAfter`).
     *          프레임을 열 때(`openFrame`) 입력이 다 들어갔으면 지금 기다림 번호를 찍고, 그 프레임을 닫은 뒤(`closeFrame`) 배치 서명을 받는다. 서명은 닫은 자리에서 받는다 —
     *          다음 프레임을 열 때 받으면 닫은 프레임 끝의 판정(시나리오 실행기의 `onFrameEnd`)이 그 프레임을 보지 못해 정지 대기마다 호스트 프레임 하나를 더 썼다.
     *          ImGui 를 모른다(서명은 부르는 쪽이 낸다). 테스트가 프레임 차례를 직접 넣는다.
     */
    class EditorLayoutStability
    {
    public:
        /** @brief 기다림을 시작합니다. 돌려준 번호는 다음에 여는 프레임부터 찍힌다 — 지금 열려 있는 프레임은 이 기다림 앞의 화면이다. */
        [[nodiscard]] uint32 beginWait() { return ++_waitSerial; }
        /** @brief 마지막 `beginWait` 의 번호입니다. */
        [[nodiscard]] uint32 getWaitSerial() const { return _waitSerial; }
        /**
         * @brief 프레임을 엽니다. @p bInputDelivered 는 앞 단계가 넣은 입력이 이 프레임까지 다 들어갔는지입니다.
         * @details 다 들어간 프레임만 지금까지 시작한 기다림 모두의 뒤에 그리는 화면이다. 입력이 남은 프레임(끌기 · 더블클릭의 중간)에는 번호를 찍지 않는다 —
         *          찍으면 마지막 뗌이 들어간 프레임이 그 앞 프레임과 짝이 되어, 뗌의 결과가 다음 프레임에 그려지기 전에 기다림이 놓였다.
         */
        void openFrame( bool bInputDelivered ) { _openFrameTag = bInputDelivered ? _waitSerial : 0; }
        /**
         * @brief 연 프레임을 닫은 뒤 부릅니다. @p frame 은 그 프레임의 번호, @p signature 는 닫은 뒤의 배치 서명입니다.
         * @return 서명이 앞 표본과 다르면 true 입니다(부르는 쪽이 바뀐 까닭을 적는다). 사이에 빠진 프레임이 있으면 서명이 같아도 이어진 것으로 치지 않는다
         */
        [[nodiscard]] bool closeFrame( uint32 frame, uint64 signature )
        {
            const bool bChanged = _signature != signature;
            const bool bStayed  = _frame + 1 >= frame && bChanged == false;
            // 짝의 번호는 둘 중 작은 쪽이다 — 입력이 남은 프레임(0)이 낀 짝은 어느 기다림에도 서지 않는다.
            _stablePairTag = bStayed ? ( _tag < _openFrameTag ? _tag : _openFrameTag ) : 0;
            _signature     = signature;
            _frame         = frame;
            _tag           = _openFrameTag;
            return bChanged;
        }
        /** @brief @p waitSerial 이상이 찍힌 프레임 둘이 연속으로 같은 서명이면 true 입니다. 0(기다림을 시작하지 못했다)은 늘 false 다. */
        [[nodiscard]] bool isStableAfter( uint32 waitSerial ) const
        {
            return waitSerial != 0 && _stablePairTag >= waitSerial;
        }

    private:
        uint64 _signature{ 0 };     ///< 마지막으로 닫은 프레임의 배치 서명
        uint32 _frame{ 0 };         ///< `_signature` 의 프레임 번호
        uint32 _tag{ 0 };           ///< `_signature` 의 프레임이 열릴 때 찍힌 기다림 번호(입력이 남은 프레임은 0)
        uint32 _stablePairTag{ 0 }; ///< 마지막 표본이 바로 앞 표본과 같으면 두 표본의 번호 중 작은 쪽, 다르면 0
        uint32 _waitSerial{ 0 };    ///< 마지막 `beginWait` 의 번호
        uint32 _openFrameTag{ 0 };  ///< 지금 열린(또는 마지막으로 연) 프레임에 찍은 기다림 번호(입력이 남은 프레임은 0)
    };

    /**
     * @class EditorAutomationInputSubsystem
     * @brief 자동화 입력 큐와 위젯 레이블의 주인입니다. 쓰는 쪽은 `EditorAutomationTags` · `EditorAutomationInput` 이다(UI 스레드).
     * @details 위젯마다 레이블을 적으므로 실제 단축키를 맡는 `EditorInputActionSubsystem` 과 나눈다 — 그 헤더(명령 · 입력 맵)가 위젯 파일마다 들지 않는다.
     */
    class EditorAutomationInputSubsystem final : public EditorSubsystem
    {
    public:
        EditorAutomationInputSubsystem();
        ~EditorAutomationInputSubsystem() override;
        EditorAutomationInputSubsystem( const EditorAutomationInputSubsystem& )            = delete;
        EditorAutomationInputSubsystem& operator=( const EditorAutomationInputSubsystem& ) = delete;

        SW_SUBSYSTEM_NAME( "EditorAutomationInputSubsystem", MemoryTag::Editor );
        void resetToFreshEditor() override;

        EditorAutomationInputState& getState() const { return *_pState; }

    private:
        unique_ptr<EditorAutomationInputState> _pState;
    };

    /**
     * @struct EditorAutomationTags
     * @brief 패널이 위젯을 그린 직후 남기는 레이블입니다. 테스트가 켜졌을 때만 기록합니다.
     */
    struct SW_EDITOR_API EditorAutomationTags
    {
        /** @brief 레이블 하나입니다. 위젯이 그려진 프레임의 ID 와 화면 사각형(ImGui 좌표)을 담습니다. */
        struct Tag
        {
            float2 _min{};
            float2 _max{};
            uint32 _itemID{ 0 };
            uint32 _windowID{ 0 };         ///< 위젯을 그린 ImGui 창. 누를 점의 최상위 창이 이 창(또는 그 조상 · 이 위젯이 담은 자식 창)이 아니면 가려진 것이다(`EditorAutomationInput::hoverMark`)
            uint32 _viewportID{ 0 };       ///< 위젯이 그려진 뷰포트. 떠 있는 창(자기 플랫폼 창)이면 마우스를 옮길 때 그 뷰포트를 "커서 아래" 로 알린다
            uint32 _frame{ 0 };            ///< 기록한 ImGui 프레임 번호. 지난 프레임에 그려지지 않은 위젯을 누르지 않게 한다
            uint32 _stableStartFrame{ 0 }; ///< 사각형 · 뷰포트 · 잘림이 지금 값으로 이어서 그려진 첫 프레임(그 사이 빠진 프레임이 있으면 다시 센다)
            bool   _bClipped{ false };     ///< 사각형 가운데(클릭이 닿는 점)가 그린 창의 보이는 영역 밖이다(스크롤 아래 · 가장자리에 걸침). 입력 단계가 그 창을 스크롤해 보이게 한 뒤 누른다

            /**
             * @brief 두 프레임 연속 같은 자리에 그려졌으면 true 입니다 — 입력 단계가 이때까지 시계를 붙잡는다(창이 열리며 자리를 잡는 중이면 기다린다).
             * @details 도킹과 팝업이 자리를 잡는 동안 입력하지 않도록 Playwright 의 "stable" 확인처럼 연속 프레임의 위치를 비교한다.
             */
            [[nodiscard]] bool isStable() const { return _frame > _stableStartFrame; }
        };

        /** @brief 바로 앞에 그린 위젯(ImGui "last item")을 @p pKey 로 기록합니다. 테스트가 꺼져 있으면 아무것도 하지 않습니다. */
        static void record( const utf8* pKey );
        /**
         * @brief `record` 와 같되 이름을 서식(`formatstring` — `%#`)으로 짓습니다: `recordFormat( "hierarchy.row.%#", name )`. 테스트가 꺼져 있으면 글을 짓지 않습니다.
         * @details 행 · 항목마다 고유한 표식을 쓴다. 테스트가 꺼져 있으면 문자열을 만들지 않으며, 길이가 128 바이트를 넘으면 버퍼를 늘려 잘리지 않게 한다.
         */
        template <typename... Args>
        static void recordFormat( string_view format, const Args&... args )
        {
            if ( isEnabled() == false )
                return;
            StringBuilder<constant::buffer::kMax128> key;
            key.appendFormat( format, args... );
            record( key.c_str() );
        }
        /**
         * @brief `record` 와 같되, 바로 앞 위젯이 입력 칸 + 오른쪽 레이블 글이면 사각형을 입력 칸(`ImGui::CalcItemWidth()`)까지만 남깁니다.
         * @details 레이블이 붙은 위젯의 "last item" 은 레이블 글까지 덮어, 좁은 창에서 그 가운데가 레이블 글(눌러도 열리지 않는 곳) 위에 놓인다.
         */
        static void recordInputFrame( const utf8* pKey );
        /** @brief 화면 픽셀 사각형(@p min 에서 @p max)을 @p pKey 로 기록합니다. 좌표를 변환해 그리는 캔버스(노드 그래프) 안의 위젯이 화면 좌표로 바꿔서 넘깁니다. */
        static void recordRect( const utf8* pKey, const float2& min, const float2& max );
        /** @brief `recordRect` 와 같되 이름을 서식으로 짓습니다(`recordFormat` 과 같다). 테스트가 꺼져 있으면 글을 짓지 않습니다 — 핸들 · 핀 · 키마다 프레임마다 도는 곳은 이것을 쓴다. */
        template <typename... Args>
        static void recordRectFormat( const float2& min, const float2& max, string_view format, const Args&... args )
        {
            if ( isEnabled() == false )
                return;
            StringBuilder<constant::buffer::kMax128> key;
            key.appendFormat( format, args... );
            recordRect( key.c_str(), min, max );
        }
        /** @brief 기록된 레이블을 찾습니다. 이번 프레임이나 지난 프레임에 기록된 것만 반환합니다. 없으면 false 입니다. */
        [[nodiscard]] static bool tryGet( string_view key, Tag& outMark );
        /**
         * @brief 레이블 @p key 가 다음에 기록될 때 그린 창의 보이는 영역 밖이면 그 창을 스크롤해 보이게 합니다(한 번).
         * @details 입력 단계가 누르기 전에 부른다 — 언리얼 Automation Driver · Playwright 처럼 대상을 보이게 한 뒤 누른다. 배치가 바뀌어 버튼이 스크롤 아래로 밀려도 시나리오는 그대로다.
         */
        static void requestScrollIntoView( string_view key );
        /**
         * @brief 실행기가 테스트를 켜고 끌 때 호출합니다. 끄면 레이블과 남은 입력을 비웁니다.
         * @return 에디터 범위가 없어 기록할 곳이 없으면 false 입니다(켠 것으로 치지 않는다 — 부른 쪽이 오류로 알린다).
         */
        [[nodiscard]] static bool setEnabled( bool bEnabled );
        /** @brief 레이블을 기록하는 중이면 true 입니다. 레이블 문자열을 만드는 데 비용이 드는 곳(항목마다 다른 레이블)이 먼저 확인합니다. */
        static bool isEnabled();
    };

    /** @brief 레이블의 누를 점에 포인터를 두었을 때 그 점의 입력을 받는 쪽입니다(`EditorAutomationInput::hoverMark` · `pressMark`). */
    ENUM()
    enum class EditorTagHit : uint8
    {
        Missing,   ///< 레이블이 지난 프레임에 그려지지 않았다
        Pending,   ///< 아직 판정할 표본이 없다(포인터가 그 점에 닿은 프레임이 아직 끝나지 않았다) — 다음 프레임에 다시 묻는다
        Reachable, ///< 그 점의 최상위 창이 레이블 주인이다 — 누르면 레이블이 받는다
        Covered,   ///< 다른 창(오버레이 툴바 · 팝업 · 모달)이 그 점을 덮어 누르면 그쪽이 받는다
    };

    /**
     * @struct EditorAutomationInput
     * @brief 다음 프레임에 넣을 입력 이벤트 큐입니다. 테스트 단계 하나가 이벤트 몇 개를 넣고 `Continue` 를 반환하면 다음 프레임에 들어갑니다.
     * @details ImGui 는 같은 프레임의 누름과 뗌을 프레임마다 하나씩 흘려 처리한다(trickle). 그래서 클릭은 누르기와 떼기 두 단계로 나눠 넣는다.
     */
    REFLECT( DevReflect )
    struct SW_EDITOR_API EditorAutomationInput
    {
        REFLECT_BODY( DevReflect );
        static void setMouseButton( int32 button, bool bDown, bool bFreshClick = false );
        static void typeText( string_view utf8Text );
        /** @brief 세로 휠을 @p notches 눈금 돌립니다(양수면 위로). 커서 아래 창이 받는다. */
        static void scrollMouseWheel( float32 notches );
        /**
         * @brief OS 파일 끌어 놓기를 흉내 냅니다 — 화면 좌표 @p screenPosition 위로 들어와(Enter · Over) @p listPath 를 놓습니다(Drop).
         * @details 창 처리기와 같은 입구(`EditorFileDrop::postAtScreenPosition`)라 받는 창의 길이 OS 놓기와 같다. 한 번에 넣는다 — 받는 창은 다음 그리기에서 꺼낸다.
         */
        static void dropFiles( const vector<string>& listPath, const float2& screenPosition );
        /**
         * @brief 이 뒤에 넣는 이벤트는 다음 ImGui 프레임에 들어갑니다.
         * @details 플랫폼 백엔드가 프레임마다 실제 커서를 넣으므로 누름과 뗌을 한 프레임에 몰면 뗄 때 커서가 위젯 밖에 있다. 그래서 뗌 앞에서 끊고 커서를 다시 옮긴다.
         */
        static void waitNextFrame();
        /** @brief 키 하나를 누르거나 뗍니다. ImGuiKey 값을 쓰며, 수정자는 왼쪽 키(ImGuiKey_LeftCtrl 등)입니다 — ImGui 가 그 키로 수정자를 만들고 에디터 입력 맵으로 가는 길도 같은 키를 본다. */
        static void setKey( int32 imguiKey, bool bDown );
        /**
         * @brief 키 이름을 ImGuiKey 값으로 찾습니다. `ImGui::GetKeyName` 의 문자열이며 "Enter", "Escape", "A", "F5" 가 있고, 수정자는 "Ctrl", "Shift", "Alt" 입니다.
         * @return 없는 이름이면 false 입니다.
         */
        [[nodiscard]] static bool tryGetKeyByName( string_view name, int32& outImguiKey );
        /**
         * @brief 레이블 위에 포인터를 두는 입구입니다 — 레이블의 @p anchor 위치(0..1, 가운데가 (0.5, 0.5))에 커서를 붙잡고(`releaseMouseHold` 까지 프레임마다 다시 넣는다)
         *        그 점에 누가 닿는지 판정합니다. 가려졌으면 @p outCoverName 에 덮은 창 이름을 넣습니다.
         * @details 레이블을 누르거나 호버하는 모든 길(시나리오 `EditorClick` · `EditorDrag` · `EditorHover`, 자체 테스트)이 이 입구와 `pressMark` 만 거친다 — 레이블 좌표로
         *          포인터를 옮기는 다른 공개 함수는 없다(끌기는 판정한 점에서 재는 `moveByOffset`). 판정은 포인터가 그 점에 있던 프레임의 최상위 창(ImGui `HoveredWindow`)이 레이블 주인인지다: 레이블을 그린 창,
         *          그 조상(제목 표시줄 · 도크 탭 · 열린 메뉴 머리), 레이블 사각형 안에 든 자식 창(목록 상자처럼 레이블이 담은 내용). 잘림 검사(`_bClipped`)는 창 밖으로
         *          잘린 것만 잡아, 같은 창 위의 오버레이(씬 뷰 하단 툴바 자식 창) · 팝업에 가려지면 누름이 그쪽으로 가고 단계는 성공했다.
         *          언리얼 Automation Driver 의 hit-test 확인 · Playwright actionability 의 "receives events"(elementFromPoint) 와 같은 자리다.
         *          붙잡기는 플랫폼이 다음 프레임에 넣는 실제 커서가 호버를 풀지 않게 한다(누른 채 두는 `EditorClick state="Down"` · 뷰포트 비행).
         * @return `Pending` 이면 다음 프레임에 다시 부른다. `Reachable` 일 때만 누른다(`pressMark` 도 같은 판정을 다시 본다).
         */
        [[nodiscard]] static EditorTagHit hoverMark( string_view key, const float2& anchor, string& outCoverName );
        /**
         * @brief 레이블을 누르는 입구입니다 — `hoverMark` 와 같은 판정이 `Reachable` 일 때만 그 점으로 옮기고 @p button 을 누르는 이벤트를 넣습니다. 아니면 아무것도 넣지 않고 판정을 돌려줍니다.
         * @details 붙잡기는 건드리지 않는다 — 누른 채 둘 단계는 붙잡은 채로, 한 번 누르고 놓을 단계는 먼저 `releaseMouseHold` 하고 부른다. 수정자 키는 이 앞에 넣는다.
         */
        [[nodiscard]] static EditorTagHit pressMark( string_view key, const float2& anchor, int32 button, string& outCoverName, bool bFreshClick = false );
        /**
         * @brief 마지막으로 닿는다고 판정한 점(`hoverMark` · `pressMark` 가 `Reachable` 을 돌려준 점)에서 @p offset 픽셀만큼 떨어진 곳으로 포인터를 옮기는 이벤트를 넣습니다.
         *        끌기의 시작 · 중간 · 끝 점이 이 입구로만 움직인다 — 언리얼 Automation Driver 의 `MoveByOffset` 과 같은 자리다.
         * @details 좌표를 받는 포인터 옮기기(`moveMouse`)는 비공개다 — 레이블 좌표로 손 옮겨 누르면 가림 판정을 건너뛰어 오버레이가 덮어도 단계가 성공했다(editor.gizmo_top_level).
         *          기준점은 판정한 때의 점이라, 끄는 동안 레이블이 움직여도(기즈모 가운데) 끌기 경로는 누른 점에서 잰다. 판정한 점은 `moveMouseAway` 가 지운다.
         * @return 판정한 점이 없으면(조준 · 누름이 `Reachable` 이 아니었다) 아무것도 넣지 않고 false 입니다.
         */
        [[nodiscard]] static bool moveByOffset( const float2& offset );
        /** @brief 레이블의 @p anchor 위치로 옮겨 @p button 을 놓는 이벤트를 넣습니다. 레이블이 사라졌으면(누름이 팝업을 닫았다) 그 자리에서 놓고 false 입니다 — 그래도 놓아야 버튼이 눌린 채 남지 않는다. */
        static bool releaseTag( string_view key, const float2& anchor, int32 button );
        static void releaseMouseHold();
        /** @brief 앞 단계가 넣은 이벤트가 아직 ImGui 에 다 들어가지 않았으면 true 입니다. 입력 단계는 앞 입력이 다 들어간 뒤에 자리를 본다. */
        [[nodiscard]] static bool hasPendingEvents();
        /**
         * @brief 키 · 글 입력을 받을 곳(초점 창과 그 사각형, 활성 · 내비 위젯, 열린 팝업 수)이 두 프레임 연속 같으면 true 입니다.
         * @details 키 · 글 단계에는 누를 레이블이 없다 — 그 대상은 키보드 초점이다. 클릭이 연 팝업 · 입력 칸이 초점을 잡는 데 한두 프레임이 걸린다.
         *          표본은 프레임을 닫은 자리에서 뜬다(`sampleClosedFrame`) — 프레임 끝에 물으면 방금 닫은 프레임과 그 앞 프레임을 견준다.
         */
        [[nodiscard]] static bool isKeyboardTargetStable();
        /**
         * @brief 화면이 자리 잡기를 기다리기 시작합니다. 돌려준 번호를 `isLayoutStableAfter` 에 넘깁니다.
         * @details 번호는 에디터가 다음에 여는 프레임에 찍힌다(`flushIntoImGui`). 앞 단계(개발 명령 · 입력 · 변수)는 이 호출 전에 다 돌았고, 그 요청은 다음 프레임이 열릴 때
         *          받아들여지므로, 이 번호 이상이 찍힌 프레임은 앞 단계를 모두 반영해 그린 화면이다 — 효과가 몇 프레임 뒤에 나오는지 세지 않는다.
         *          여러 프레임에 나눠 들어가는 입력(끌기 · 더블클릭)은 마지막 이벤트가 들어간 프레임부터 찍힌다 — 그 앞 프레임은 앞 단계를 다 받지 않았다.
         */
        [[nodiscard]] static uint32 beginStabilityWait();
        /** @brief 마지막 `beginStabilityWait` 의 번호입니다. 상태가 새로 만들어졌으면(에디터 범위를 다시 세움) 0 부터 다시 센다. */
        [[nodiscard]] static uint32 getStabilityWaitSerial();
        /**
         * @brief `beginStabilityWait` 가 준 @p waitSerial 이상이 찍힌 프레임 둘이 연속으로 같은 배치면 true 입니다 — 보이는 창 모두의 자리(위치 · 크기 · 도크 노드 · 뷰포트 · 접힘),
         *        메인 뷰포트 크기, 열린 팝업 수.
         * @details 창 크기 바꾸기 · 레이아웃 재설정 · 패널 열기 뒤 도킹이 자리를 잡는 데 몇 프레임이 걸린다 — 시나리오가 그것을 고정 대기로 때우지 않게 한다(`EditorWaitStable`).
         *          위젯 하나의 자리(`EditorAutomationTags::Tag::isStable`)를 창 전체로 넓힌 것이다. 기록이 꺼져 있으면(표본이 없다) false 다.
         */
        [[nodiscard]] static bool isLayoutStableAfter( uint32 waitSerial );
        /** @brief 창 배치 서명이 마지막으로 바뀐 까닭입니다(움직인 창 이름 등) — 자리 잡기 시한 초과를 알릴 때 붙인다. 표본이 없으면 빈 글입니다. */
        [[nodiscard]] static string describeLastLayoutChange();
        /** @brief 큐에서 다음 프레임 경계까지를 ImGuiIO 에 넣습니다. `ImGuiEditor::beginFrame` 이 플랫폼 newFrame 뒤에 호출합니다. 넣기 전에 포인터 표본을 남기고, 큐가 비었으면 여는 프레임에 기다림 번호를 찍는다. */
        static void flushIntoImGui();
        /**
         * @brief 방금 닫은 프레임의 창 배치(`isLayoutStableAfter` 의 재료)와 키보드 대상(`isKeyboardTargetStable` 의 재료)을 표본으로 남깁니다. `ImGuiEditor::endFrame` 이 `ImGui::Render` 뒤에 호출합니다.
         * @details 닫은 자리에서 뜬다 — 이 호스트 프레임 끝의 판정(시나리오 실행기의 `onFrameEnd`)이 이 프레임까지 본다. 다음 프레임을 열 때 뜨면 판정이 한 프레임 늦는다.
         */
        static void sampleClosedFrame();

    private:
        /** @brief 마우스를 옮깁니다. @p viewportID 가 0 이 아니면 그 뷰포트를 커서 아래 뷰포트로 알립니다. 입구(`pressMark` · `releaseTag` · `moveMouseAway` · `moveByOffset`)만 부른다. */
        static void moveMouse( const float2& position, uint32 viewportID = 0 );
        /** @brief 붙잡기를 풀고 포인터를 화면 밖으로 치웁니다 — 테스트가 끝날 때 다음 테스트의 호버를 흐리지 않게 한다. */
        FUNCTION( TestCallable )
        static void moveMouseAway();
    };
} // namespace sw::editor
