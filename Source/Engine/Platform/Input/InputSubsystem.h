/**
 * @file InputSubsystem.h
 * @brief App 과 Game 이 쓰는 입력 장치 레지스트리, 락프리 비동기 이벤트 큐, 이벤트 디스패치를 한데 모은 허브입니다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/Queue/ConcurrentQueue.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Time/TimePoint.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/Device/GamepadDevice.h"
#include "Engine/Platform/Input/Device/KeyboardDevice.h"
#include "Engine/Platform/Input/Device/MouseDevice.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Platform/Input/Virtual/VirtualCursor.h"
#include "Engine/Platform/Window/CursorShape.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct InputSettings;
    struct NativeWindowEvent;
    struct PlatformInputEvent;
    struct WindowTextInputArea;
    struct WindowTextInputEvent;

    class InputMap;
    class InputTriggerEvaluator;

    enum class WindowPointerLock : uint8;

    /**
     * @brief 키보드(키 조회와 글자 입력)를 지금 누가 받는지 나타냅니다(`InputSubsystem::claimKeyboardFocus`).
     * @details `Game` 이 아니면 게임 쪽 조회(`InputSubsystem::isKeyDown`, 통합 InputMap 의 키보드 바인딩)는 "안 눌림" 이고, 글자는 그 주인의
     *          콜백에만 간다. 장치 상태는 계속 갱신한다.
     *          열거자 순서가 우선순위다. 여럿이 함께 쥐면 뒤의 것이 받는다(글 칸을 쓰다 콘솔을 열면 콘솔, 도구 창으로 가면 도구).
     */
    ENUM()
    enum class InputKeyboardFocus : uint8
    {
        Game = 0,   ///< 게임 코드와 통합 InputMap 이 받습니다.
        UI,         ///< 런타임 UI 의 글자 입력 필드가 포커스를 가진 동안 받습니다(`UISubsystem` 이 잡고 놓습니다).
        DevConsole, ///< 게임 창의 개발 콘솔이 열려 있는 동안 받습니다.
        /**
         * @brief 게임 화면 밖의 도구 창(에디터 패널 · 떼어 낸 OS 창)이 키보드를 가진 동안 받습니다. 도구는 자기 맵을 `InputMap::setKeyboardFocusIgnored` 로 읽습니다.
         * @details 도구 창의 키도 이 매니저의 장치에 넣어 입력 맵 하나로 판정하되(에디터 단축키), 그동안 게임 쪽 조회는 그 키를 보지 않는다 — Ctrl+S 가 게임의 S 로 새지 않게.
         */
        Tool,
        Count,
    };

    /**
     * @struct InputPressInstant
     * @brief 이번 프레임에 컨트롤 하나가 눌린 순간입니다(CS2 식 서브틱 입력 — 클릭한 순간의 시선으로 쏜다).
     * @details 프레임 안의 자리와, 그 순간 직전까지 이 프레임에 쌓인 마우스 원시 이동량(시선 누적)을 함께 준다. 게임은 프레임 시작의 시선에
     *          `_lookDeltaBefore` 를 자기 감도로 더해 그 순간의 시선을 만든다. 폴링하는 장치(패드)의 누름은 폴링한 순간 = 프레임 끝(1)이다.
     */
    struct InputPressInstant
    {
        float2  _lookDeltaBefore{};     ///< 프레임 시작부터 누름 직전까지의 마우스 원시 이동량(`RawInputEvent` 의 원시 델타 합)
        float32 _frameFraction{ 0.0f }; ///< 0 = 프레임 창의 시작, 1 = 이번 `beginFrame`
        int64   _timeMicroseconds{ 0 }; ///< 누름이 큐에 들어온 시각(단조 시계). 가상 입력이면 0 이다

        /**
         * @brief 프레임 전체의 시선 입력(`getFrameLookDelta`) 중 누름 직전까지의 비율을 축마다 줍니다.
         * @details 시선 액션의 값(감도 · 반전을 거친 것)에 곱하면 그 순간까지의 시선 이동이 된다. 원시 이동량 자체에 감도를 다시 곱하지 않으므로 액션의 가공이 그대로 남는다.
         *          프레임 안에서 이동 방향이 오갔으면 비율이 0..1 밖일 수 있다(앞에서 크게 돌렸다가 되돌린 경우) — 가공이 선형이라 그대로 곱해도 맞다.
         *          프레임 전체 이동량이 그 축에서 0 이면(스틱처럼 이벤트가 아닌 시선) 비율은 1 이다 — 폴링한 값은 프레임 끝의 것이다.
         */
        float2 computeLookFraction( const float2& frameLookDelta ) const
        {
            const float32 fractionX = frameLookDelta._x != 0.0f ? _lookDeltaBefore._x / frameLookDelta._x : 1.0f;
            const float32 fractionY = frameLookDelta._y != 0.0f ? _lookDeltaBefore._y / frameLookDelta._y : 1.0f;
            return float2{ fractionX, fractionY };
        }
    };

    /**
     * @class InputClaimList
     * @brief 구독을 쥔 동안 남는 값들의 목록입니다(쥔 차례 — 뒤가 나중). 구독이 풀리면 그 값을 빼고 주인에게 알립니다.
     * @details 값 · 번호 · 구독을 한 자리에 둔다 — 마우스 잠금 · 방아쇠 효과 · 공유 레이어가 넣고 빼는 규칙을 저마다 적지 않는다. 구독이 이 객체를 가리키므로 옮기지 않는다.
     */
    template <typename TValue>
    class InputClaimList
    {
    public:
        /** @param onReleased 구독이 풀려 값 하나를 뺀 뒤 부릅니다. 할 일이 없으면 빈 델리게이트입니다. */
        explicit InputClaimList( Delegate<void()> onReleased )
            : _listClaim{}
            , _onReleased{ std::move( onReleased ) }
            , _lastID{ 0 }
            , _subscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &InputClaimList::release, this ) }
        {
        }

        /** @brief 값을 맨 뒤에 넣고 구독을 냅니다. */
        [[nodiscard]] Subscription add( TValue value )
        {
            _listClaim.push_back( Claim{ std::move( value ), ++_lastID } );
            return _subscriptionTarget.makeSubscription( _lastID );
        }
        /** @brief 값을 모두 비우고 낸 구독을 무효로 합니다. 알리지 않습니다. */
        void clear()
        {
            _subscriptionTarget.detachAll();
            _listClaim.clear();
        }
        /** @brief 쥔 것이 없으면 true 입니다. */
        bool isEmpty() const { return _listClaim.empty(); }
        /** @brief 가장 나중에 쥔 값입니다. 없으면 nullptr 입니다. */
        const TValue* findLast() const { return _listClaim.empty() ? nullptr : &_listClaim.back()._value; }
        /** @brief 쥔 차례로 값마다 @p visit 를 부릅니다. */
        template <typename TVisit>
        void forEach( TVisit&& visit )
        {
            for ( Claim& claim : _listClaim )
            {
                visit( claim._value );
            }
        }

    private:
        struct Claim
        {
            TValue _value{};
            uint64 _id{ 0 };
        };

        void release( uint64 id )
        {
            (void)VectorUtil::removeSingleBy<&Claim::_id>( _listClaim, id );
            if ( _onReleased.isBound() )
                _onReleased();
        }

    private:
        vector<Claim>                _listClaim;
        Delegate<void()>             _onReleased;
        uint64                       _lastID;
        Subscription::Target<uint64> _subscriptionTarget; ///< 맨 끝 — 다른 멤버보다 먼저 닫힌다
    };

    /**
     * @class KeyboardFocusClaims
     * @brief 키보드를 쥔 주인들과, 그 가운데 지금 받는 쪽입니다(`InputKeyboardFocus` 순서가 우선순위). 입력기 · 마우스 잠금을 맞추는 일은 받는 쪽이 바뀔 때 주인이 합니다.
     */
    class SW_API KeyboardFocusClaims
    {
    public:
        /** @param onChanged 받는 쪽이 바뀐 뒤 부릅니다. */
        explicit KeyboardFocusClaims( Delegate<void()> onChanged );

        /** @brief @p owner 가 쥡니다(`InputSubsystem::claimKeyboardFocus`). */
        [[nodiscard]] Subscription claim( InputKeyboardFocus owner );
        /** @brief 쥔 것을 모두 비우고 낸 구독을 무효로 합니다. 알리지 않습니다. */
        void clear();
        /** @brief 지금 키보드를 받는 쪽입니다(아무도 쥐지 않았으면 `Game`). */
        InputKeyboardFocus getFocus() const { return _focus; }

    private:
        /** @brief 주인 @p ownerID(`InputKeyboardFocus`)의 구독 하나가 풀렸습니다. */
        void release( uint64 ownerID );
        /** @brief 쥔 주인들에서 받을 쪽을 다시 고르고, 바뀌었으면 알립니다. */
        void refresh();

    private:
        uint32                       _arrClaimCount[kEnumCount<InputKeyboardFocus>]; ///< 주인마다 쥔 구독 수
        Delegate<void()>             _onChanged;
        InputKeyboardFocus           _focus;
        Subscription::Target<uint64> _subscriptionTarget; ///< 맨 끝 — 다른 멤버보다 먼저 닫힌다
    };

    /**
     * @class VirtualInputStack
     * @brief 붙은 가상 입력 원천들입니다(뒤가 위). 맨 위만 이벤트를 내고, 배타 · OS 장치 막기는 붙임마다의 값에서 정해집니다.
     * @details 장치 상태를 지우거나 패드 세션을 바꾸는 일은 주인(`InputSubsystem`)이 붙임이 바뀐 뒤에 한다.
     */
    class SW_API VirtualInputStack
    {
    public:
        /** @param onReleased 붙임의 구독이 풀리면 그 번호로 부릅니다. 받는 쪽이 `findIndex` · `popFrom` 으로 뗍니다. */
        explicit VirtualInputStack( Subscription::Target<uint64>::ReleaseFunction onReleased );

        /** @brief @p source 를 맨 위에 쌓습니다. 이미 붙어 있으면 아무것도 하지 않고 false 입니다. */
        [[nodiscard]] bool push( IVirtualInputSource& source, VirtualInputMode mode );
        /** @brief 맨 위 붙임의 구독을 냅니다. */
        [[nodiscard]] Subscription issueTop();
        /** @brief 붙임 @p index 와 그 위를 모두 떼고, 그 구독들을 무효로 합니다. @return 붙임 @p index 가 붙은 뒤 지난 프레임 수입니다. */
        uint32 popFrom( size_t index );
        /** @brief 모두 떼고 낸 구독을 무효로 합니다. */
        void clear();
        /** @brief 구독 번호 @p id 의 붙임 자리입니다. */
        [[nodiscard]] optional<size_t> findIndex( uint64 id ) const;

        /** @brief 맨 위 원천의 이번 프레임 이벤트를 @p inoutListEvent 뒤에 붙이고(가상 표시를 켠다), 멈춘 원천까지 프레임 번호를 하나 올립니다. */
        void emitFrame( vector<RawInputEvent>& inoutListEvent );
        /** @brief 모든 붙임의 프레임 번호를 @p frameCount 만큼 되돌립니다(실제 프레임이 아니었다 — `InputSubsystem::runVirtualFrames`). */
        void rewindFrames( uint32 frameCount );
        /** @brief 맨 위 붙임의 OS 장치 막기를 정합니다. 배타가 아니면 켜지 못하고 false 입니다. */
        bool setOSDeviceInputBlocked( bool bBlocked );

        size_t getCount() const { return _listAttachment.size(); }
        /** @brief 맨 위 원천입니다. 없으면 nullptr 입니다. */
        IVirtualInputSource* findTop() const { return _listAttachment.empty() ? nullptr : _listAttachment.back()._pSource; }
        /** @brief @p source 가 붙어 있으면 true 입니다. */
        bool contains( const IVirtualInputSource& source ) const;
        /** @brief 배타 붙임이 하나라도 있으면 true 입니다. */
        bool hasExclusive() const;
        /** @brief OS 장치를 막는 붙임이 하나라도 있으면 true 입니다. */
        bool isOSDeviceInputBlocked() const;
        /** @brief @p source 를 붙인 뒤 지난 프레임 수입니다. 붙어 있지 않으면 0 입니다. */
        uint32 getFrameIndex( const IVirtualInputSource& source ) const;

    private:
        struct Attachment
        {
            IVirtualInputSource* _pSource{ nullptr };                  ///< 붙인 원천(빌림)
            uint64               _id{ 0 };                             ///< 주인 구독의 id
            uint32               _frameIndex{ 0 };                     ///< 붙인 뒤 `beginFrame` 횟수이며, 원천에 넘기는 프레임 번호
            VirtualInputMode     _mode{ VirtualInputMode::Exclusive }; ///< 이 붙임의 모드
            bool                 _bOSDeviceInputBlocked{ false };
        };

    private:
        vector<Attachment>           _listAttachment;
        uint64                       _lastID;             ///< 마지막으로 내준 번호입니다(0 은 없음)
        Subscription::Target<uint64> _subscriptionTarget; ///< 맨 끝 — 다른 멤버보다 먼저 닫힌다
    };

    /**
     * @class InputSubsystem
     * @brief 다형 IInputDevice 를 등록하고 관리하며, 락프리 원시 이벤트 큐로 OS 메시지를 프레임에 맞추는 중앙 허브입니다.
     * @details 모듈이 단 콜백(글자 입력, 조합)은 건 쪽이 자기 종료에서 뗀다.
     */
    REFLECT( DevReflect )
    class SW_API InputSubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 장치 입력이다. 재생은 기록한 의도로 돈다
        using TextInputDelegate                                    = Delegate<void( string_view )>;

        InputSubsystem();
        ~InputSubsystem() override;

        InputSubsystem( const InputSubsystem& )            = delete;
        InputSubsystem& operator=( const InputSubsystem& ) = delete;

        // ------------------------------------------------------------------------------
        // 1) 수명 주기와 프레임 제어
        // ------------------------------------------------------------------------------
        /** @brief 이 서비스에 붙은 맵이 모두 쓰는 판정 문턱 · 규칙입니다(`initialize` 뒤에만 부른다). */
        const InputTriggerEvaluator& getTriggerRules() const;

        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "Input", MemoryTag::EngineMisc );
        /** @brief 초기화하고 엔진 설정의 정책(`EngineConfig::_bBackgroundGamepadInput`)을 겁니다. 서버는 이벤트가 오지 않는 장치 목록이다. */
        SubsystemInitResult initializeSubsystem() override;
        void                shutdownSubsystem() override { shutdown(); }
        void                resetGameInstanceState( GameInstanceBoundary boundary ) override;
        const utf8*         findGameInstanceStateName() const override;

        /**
         * @brief 프레임을 시작합니다. 장치를 폴링하고, 락프리 큐를 비워 이벤트를 들어온 순서대로 적용하고, 프레임 엣지를 맞춥니다.
         * @details 창 메시지는 `processNativeEvent` 가 큐에 넣기만 한다. 장치 상태를 바꾸는 경로는 여기 하나뿐이다.
         *          메시지를 받을 때 상태를 바로 바꾸면, 여기서 엣지를 지운 뒤 재생할 때 이미 눌린 키라서 "새로 눌림" 이 사라진다.
         *          끝에서 통합 InputMap(`getInputMap()`)을 갱신하므로, 그 맵을 따로 `update()` 하면 한 프레임에 두 번 흐른다.
         *          따로 만든 InputMap 은 만든 쪽이 갱신한다.
         * @param unscaledDeltaTime 지난 프레임의 실제 시간(초, 게임 시간 배율 · 정지와 무관)입니다. 진동 · 가상 커서 · 길게 누르기 · 이벤트의 프레임 안 자리가 이 값으로 흐릅니다.
         */
        void beginFrame( RealSeconds unscaledDeltaTime );
        /** @brief 프레임을 마치며 엣지 플래그와 원시 델타를 리셋합니다. */
        void endFrame();
        /**
         * @brief 이번 프레임의 순간 입력(눌림 · 뗌 · 마우스 이동 · 휠)을 숨기고 입력 맵을 다시 평가합니다. 누르고 있는 상태는 그대로입니다.
         * @details 배속 프레임은 게임 걸음을 여러 번 돌고 입력은 한 프레임 것이라, 둘째 걸음부터 숨겨야 누름이 한 번만 발동한다. 겹쳐 부를 수 있고 마지막 `restoreFrameEdges` 가 되돌린다.
         *          게임 스레드에서 걸음 사이에만 부른다(틱 워커가 도는 동안 부르지 않는다).
         */
        void hideFrameEdges();
        /** @brief `hideFrameEdges` 와 짝입니다. 마지막 짝이 숨긴 값을 되돌려 UI · 프레임 관찰자가 이번 프레임의 입력을 봅니다. */
        void restoreFrameEdges();
        /** @brief 창이 포커스를 가지고 있는지입니다(포커스 메시지로 갱신하며, 창 없는 테스트에서는 true). 감시 값 `Input.WindowFocused` 가 읽는다. */
        bool isWindowFocused() const { return _bWindowFocused == SW_TRUE; }
        /**
         * @brief 앱이 멈췄습니다(창 수명 이벤트 — 감사 P-6). 패드의 진동 · 방아쇠 효과를 지금 끄고, 눌린 입력은 큐 순서 안에서 놓습니다(포커스를 잃을 때와 같은 길).
         * @details 창 포커스 상태(`isWindowFocused`)는 바꾸지 않는다 — 멈춤을 흉내 내는 데스크톱에서는 돌아온 뒤 포커스 이벤트가 오지 않는다.
         */
        void onAppSuspended();

        // ------------------------------------------------------------------------------
        // 2) 락프리 원시 이벤트 큐(Lock-Free Event Queue)
        // ------------------------------------------------------------------------------
        /** @brief OS 창 스레드나 백그라운드 폴러에서 잠금 없이 원시 이벤트를 넣습니다. 넣는 순간의 시각을 이벤트에 적습니다. 지금 모으는 입력 프레임(`getCollectingInputFrame`)에 적용됩니다. */
        bool postRawEvent( const RawInputEvent& rawEvent );
        /**
         * @brief 에디터 UI(ImGui)가 받은 키를 엔진 입력 맵에 넘깁니다(`EditorInputActionSubsystem`). 지금 모으는 입력 프레임에 적용됩니다.
         * @details 배타 가상 입력(시나리오)이 OS 이벤트를 버려도 이 이벤트는 남는다 — 시나리오가 ImGui 에 넣은 키가 같은 길로 닿는다. 출처는 큐 칸이 들고 `RawInputEvent` 에는 싣지 않는다.
         */
        bool   postEditorRawEvent( const RawInputEvent& rawEvent );
        uint32 getPendingRawEventCount() const { return _queueRawEvent.size(); }

        /**
         * @brief 이번 프레임에 @p slot 이 눌린 순간을 찾습니다. 이번 프레임에 눌리지 않았으면 false 입니다.
         * @details 이벤트로 눌렸으면 그 이벤트의 자리와 시선 누적이고, 폴링으로 눌렸으면(패드) 프레임 끝(1)과 프레임 전체의 시선 누적이다. 한 프레임에 여러 번 눌렸으면 첫 누름이다.
         */
        [[nodiscard]] bool tryGetPressInstant( const InputKey& slot, InputPressInstant& outInstant ) const;
        /** @brief 이번 프레임에 쌓인 마우스 원시 이동량입니다(`InputPressInstant::_lookDeltaBefore` 와 같은 합). */
        float2 getFrameLookDelta() const { return _frameLookDelta; }

        // ------------------------------------------------------------------------------
        // 3) 다형 장치 레지스트리(Device Registry)
        // ------------------------------------------------------------------------------
        IInputDevice*   getDevice( InputDeviceType type, uint32 deviceIndex = 0 ) const;
        KeyboardDevice* getKeyboard() const { return _pKeyboard; }
        MouseDevice*    getMouse() const { return _pMouse; }
        TouchDevice*    getTouch() const { return _pTouch; }
        GamepadDevice*  getGamepad( uint32 deviceIndex = 0 ) const;
        /**
         * @brief 패드 스틱으로 마우스 커서를 움직이는 가상 커서입니다. 읽기 전용입니다 — 켜고 끄기와 스틱은 입력 맵이 정합니다(`InputMapDef::findActiveVirtualCursor`).
         * @details `beginFrame` 이 매 프레임 맵 값대로 맞추고, 켜져 있으면 스틱 · 버튼을 마우스 이동 · 버튼 이벤트로 바꿔 OS 이벤트 뒤에 적용한다.
         *          가상 입력(시나리오 · 리플레이)이 붙어 있으면 쉰다. 게임 코드가 켜는 창구를 두지 않는다 — 서비스가 묶이는 시점에 기대면 조용히 안 켜진다.
         */
        const VirtualCursor& getVirtualCursor() const { return _virtualCursor; }

        // ------------------------------------------------------------------------------
        // 4) InputMap · 장치 상태 조회
        // ------------------------------------------------------------------------------
        InputMap&       getInputMap() { return *_pInputMap; }
        const InputMap& getInputMap() const { return *_pInputMap; }

        /** @brief 로컬 사용자의 최대 수입니다(패드 슬롯 수와 같다). */
        static constexpr uint32 kMaxLocalUsers = kMaxGamepadSlot;
        /**
         * @brief 로컬 멀티를 엽니다 — 사용자 @p userCount 명(2 ~ `kMaxLocalUsers`)마다 장치를 짝지은 입력 맵을 둡니다(유니티 `InputUser` · 언리얼 로컬 플레이어마다의 Enhanced Input 자리).
         * @details 사용자 0 은 통합 맵(`getInputMap`)이고 키보드 · 마우스와 남는 패드를 쓴다. 사용자 1 부터는 통합 맵의 묶음 · 플레이어 설정 · 레이어 스택을 베낀 맵을 패드로 읽는다.
         *          짝은 연결된 패드가 나타날 때 짓고(`InputUserDevices::pairDevices`) 끊겨도 남는다. 베낀 뒤 통합 맵의 레이어를 바꿔도 다른 사용자의 맵은 그대로다.
         * @return 사용자 수가 범위 밖이거나 이미 열렸거나 통합 맵이 파일에서 읽은 묶음이 아니어서 베낄 수 없으면 알리고 false 입니다(아무것도 열지 않는다).
         */
        [[nodiscard]] bool openLocalUsers( uint32 userCount );
        /** @brief 로컬 멀티를 닫습니다. 통합 맵이 다시 모든 장치를 읽습니다. 열지 않았으면 아무것도 하지 않습니다. */
        void closeLocalUsers();
        /**
         * @brief 레이어를 모든 로컬 사용자의 맵에 넣습니다(`InputMap::pushLayer`) — 컷씬 막기 · 미니게임 문맥처럼 사람마다가 아니라 게임 전체의 것. 나중에 여는 사용자의 맵에도 넣습니다.
         * @details 주 사용자의 맵에만 넣으면 분할 화면의 다른 사람은 컷씬 동안 움직이고, 넣은 채 사용자를 열면 사본이 남아 풀 곳이 없다.
         */
        [[nodiscard]] Subscription pushSharedLayer( const hashed_string& layer, bool bBlockLower = false );
        /** @brief 레이어를 모든 로컬 사용자의 맵에서 켜 둡니다(`InputMapLayerStack::enable`). 나중에 여는 사용자의 맵에서도 켭니다. */
        [[nodiscard]] Subscription enableSharedLayer( const hashed_string& layer );
        /** @brief 로컬 멀티가 열렸으면 그 사용자 수, 아니면 1 입니다. */
        uint32 getLocalUserCount() const { return _listUserDevices.empty() ? 1u : static_cast<uint32>( _listUserDevices.size() ); }
        /** @brief 로컬 사용자 @p userIndex 의 입력 맵입니다. 사용자 0 은 늘 통합 맵이고, 열리지 않은 사용자는 nullptr 입니다. */
        InputMap* findUserMap( uint32 userIndex );
        /**
         * @brief 로컬 사용자 @p userIndex 가 지금 입력을 낼 장치를 쥐었으면 true 입니다(사용자 0 은 키보드 · 마우스가 있어 늘 true).
         * @details 짝은 패드가 끊겨도 남아(`openLocalUsers`) 짝만으로는 자리를 비웠는지 모른다. 유니티 `PlayerInput.hasMissingRequiredDevices` 와 같은 물음이다.
         */
        [[nodiscard]] bool isLocalUserConnected( uint32 userIndex ) const;

        InputGlyphStyle getActiveGlyphStyle() const { return _activeGlyphStyle; }
        void            setActiveGlyphStyle( InputGlyphStyle type );
        // 아래 콜백 칸은 칸마다 주인이 하나다(이미 차 있으면 단언). 건 쪽이 자기 종료에서 같은 @p owner 로 뗀다.
        /** @brief 키보드 포커스가 @p owner 일 때 오는 글자(UTF-8)를 받을 콜백을 겁니다. 주인(포커스)마다 칸 하나다. */
        void registerTextInputCallback( TextInputDelegate callback, InputKeyboardFocus owner = InputKeyboardFocus::Game );
        /** @brief 키보드 포커스가 @p owner 일 때 오는 조합 중 글자(IME)를 받을 콜백을 겁니다. */
        void registerTextCompositionCallback( TextInputDelegate callback, InputKeyboardFocus owner = InputKeyboardFocus::Game );
        /** @brief `registerTextInputCallback` 으로 건 @p owner 의 칸을 비웁니다. */
        void unregisterTextInputCallback( InputKeyboardFocus owner = InputKeyboardFocus::Game );
        /** @brief `registerTextCompositionCallback` 으로 건 @p owner 의 칸을 비웁니다. */
        void unregisterTextCompositionCallback( InputKeyboardFocus owner = InputKeyboardFocus::Game );

        /**
         * @brief @p owner 가 키보드를 쥡니다. 돌려준 구독이 쥔 동안이며, 쥔 주인들 가운데 우선순위(`InputKeyboardFocus` 순서)가 가장 높은 쪽이 받습니다. `Game` 은 아무도 쥐지 않은 상태라 쥘 수 없습니다.
         * @details 칸 하나에 마지막으로 쓴 쪽이 이기게 두면 주인이 저마다 "내 값일 때만 되돌린다" 를 해야 하고, 쥔 순서와 놓는 순서가 어긋나면(도구 창이 콘솔을 덮은 동안 콘솔이 사라짐) 없는 주인에게 돌아간다.
         *          포커스가 `Game` 이 아닌 동안 눌린 키는 포커스가 돌아온 뒤에도 뗄 때까지 게임에 보이지 않는다.
         *          콘솔을 닫은 Esc 가 다음 프레임에 게임의 "일시정지" 로 새지 않게 하기 위해서다. 포커스를 넘기기 전부터 눌려 있던 키(달리던 W)는 돌아오면 다시 보인다.
         */
        [[nodiscard]] Subscription claimKeyboardFocus( InputKeyboardFocus owner );
        /** @brief 지금 키보드를 받는 쪽입니다(아무도 쥐지 않았으면 `Game`). */
        InputKeyboardFocus getKeyboardFocus() const { return _keyboardFocus.getFocus(); }
        /** @brief 게임 쪽 조회가 이 키를 볼 수 있으면 true 입니다. 포커스가 `Game` 이고, 다른 포커스 동안 눌려서 아직 떼지 않은 키가 아니어야 합니다. */
        bool isKeyVisibleToGame( Key key ) const;
        /**
         * @brief 게임 쪽 조회가 패드 @p deviceIndex 의 컨트롤 @p controlIndex(버튼 0..13, 왼쪽 트리거 100, 오른쪽 트리거 101)를 볼 수 있으면 true 입니다.
         * @details 개발 콘솔이 열려 있는 동안은 모두 false 입니다 — 콘솔이 패드 A · B · 십자키로 조작되므로(디버그 키 맵) 게임이 같은 입력을 또 받으면 안 된다
         *          (shooter3d 는 패드 `Back` 이 카메라 전환과 겹친다). 콘솔이 쥔 동안 눌렸거나 닫을 때 눌려 있던 컨트롤은 뗄 때까지 가린다(닫는 B 가 게임의 B 로 새지 않게).
         *          키보드와 달리 이 가림은 `Game` 이 아닌 포커스 중 콘솔(`DevConsole`)에만 걸린다 — 런타임 UI 글자 입력 중에도 패드로 UI 를 다녀야 한다.
         *          키보드 포커스를 무시하는 맵(디버그 키 맵, UI 맵)은 이 조회를 쓰지 않고 장치 상태를 그대로 읽는다.
         */
        bool isGamepadControlVisibleToGame( uint32 deviceIndex, uint16 controlIndex ) const;

        bool wasAnyInputPressed() const;
        /**
         * @brief 이번 프레임에 새로 눌린 키보드, 마우스, 게임패드 슬롯 하나를 찾습니다(키 바인딩 창이 받을 키). 순서는 키보드, 마우스, 패드이고, 한 장치 안에서는 열거 순서입니다.
         * @details 장치 상태를 바로 본다. 키보드 포커스가 `UI` 여도 키를 받는다(바인딩 창). 개발 콘솔이 키보드를 가졌으면 키보드는 보지 않는다.
         */
        [[nodiscard]] bool tryGetFirstPressedSlot( InputKey& outSlot ) const;
        /**
         * @brief 창이 낸 조합 · 확정 글(`NativeWindowEvent::kMessageTextInput`)을 큐에 넣습니다.
         * @details 글 이벤트의 칸보다 긴 확정 글은 글자 경계에서 나눠 넣는다(입력기는 문장을 한 번에 확정할 수 있다 - 자르면 글을 잃는다). 조합 글은 `postTextComposition` 이다.
         */
        void postWindowTextInput( const WindowTextInputEvent& event );
        /** @brief 글 커서의 자리를 주 창의 입력기에 알립니다(창 픽셀). 창이 없으면 아무것도 하지 않습니다. 런타임 UI 글자 입력이 부른다. */
        void setTextInputArea( const WindowTextInputArea& area );

        // ------------------------------------------------------------------------------
        // 5) 게임플레이가 프레임마다 묻는 것만 여기서 답한다. 키, 버튼, 위치, 델타, 휠, 그리고 플랫폼에
        //    적용까지 해야 하는 잠금, 커서, 클립이다. 장치 설정(스무딩, 가속)과 드문 조회(포인터 진입과 이탈,
        //    가로 휠, 원시 델타, 잠금 모드 읽기)는 장치가 답한다(`getMouse()->setSmoothing()`).
        //    같은 답을 두 이름으로 내지 않기 위해 마우스 API 를 여기에 복제하지 않는다.
        // ------------------------------------------------------------------------------
        // 키 조회는 키보드 포커스를 따른다(`isKeyVisibleToGame`). 포커스와 상관없는 장치 상태는 `getKeyboard()` 가 답한다.
        bool isKeyDown( Key key ) const { return _pKeyboard != nullptr && isKeyVisibleToGame( key ) && _pKeyboard->isKeyDown( key ); }

        bool isMouseButtonDown( MouseButton button ) const { return _pMouse != nullptr ? _pMouse->isButtonDown( button ) : false; }

        int2 getMousePosition() const { return _pMouse != nullptr ? _pMouse->getPosition() : int2{}; }
        /** @brief 포인터의 게임 화면 안 비율(0 ~ 1, 왼쪽 위 원점)입니다. 게임 화면은 `getGameViewRect` 이고 창 전체가 아니다. 게임 화면이 없으면 0 입니다. */
        float2 getMousePositionNormalized() const;
        /** @brief 게임 화면의 창 안 사각형을 정합니다(엔진이 프레임마다 — `InputViewRect`). */
        void setGameViewRect( const InputViewRect& view ) { _gameView = view; }
        /** @brief 게임 화면의 창 안 사각형입니다. */
        const InputViewRect& getGameViewRect() const { return _gameView; }
        int2                 getMouseDelta() const;
        float32              getMouseWheel() const { return _pMouse != nullptr ? _pMouse->getMouseWheel() : 0.0f; }

        /**
         * @brief 마우스를 @p mode 로 잠그고 커서를 숨깁니다. 돌려준 구독이 풀리면 놓습니다 — 여럿이 쥐면 나중에 쥔 쪽의 방식이고, 하나라도 쥐고 있으면 풀리지 않습니다.
         * @details 칸 하나를 함께 쓰면 떠나는 조종자(이전 씬 · 하위 레벨 · 분할 화면의 다른 사람)의 놓기가 새로 빙의한 조종자의 잠금을 푼다.
         */
        [[nodiscard]] Subscription claimMouseLock( WindowPointerLock mode );
        /**
         * @brief OS 커서 모양을 바꿉니다(런타임 UI 가 호버 경로에서 푼 위젯 커서 모양으로 프레임마다 부른다). 같은 모양이면 아무것도 하지 않습니다.
         * @details 숨긴 커서(잠금)에는 적용하지 않고 기억했다가 다시 보일 때 적용한다. 에디터에서는 ImGui 가 OS 커서를 쥐므로 이 모양은 창에 보이지 않고, 게임 뷰 패널이 `getCursorShape` 를 읽어 ImGui 커서로 낸다.
         */
        void        setCursorShape( CursorShape shape );
        CursorShape getCursorShape() const { return _cursorShape; }

        /**
         * @brief 마우스 잠금을 지금 OS 에 걸어야 하는지 반환합니다.
         * @details 게임이 잠금을 요청했고(`WindowPointerLock::Released` 가 아님) 아래 조건을 모두 만족할 때만 true 이다.
         *          창이 포커스를 가지고 있고, 포커스를 잃은 뒤 클라이언트 영역을 한 번 눌렀고(활성화만으로는 다시 잠그지 않는다. 제목 표시줄이나 X 를 눌러야 하기 때문이다),
         *          Alt 를 누르고 있지 않고, 키보드 포커스가 `Game` 이다(개발 콘솔이 열려 있지 않다).
         *          게임은 마우스 시점처럼 "잠긴 동안만" 하는 일을 이 값으로 가른다.
         */
        bool isMouseLockActive() const;

        // 6) 게임패드의 방아쇠 · 배터리 · 진동은 장치에 직접 묻는다(`getGamepad( index )->getLeftTrigger()` · `getBatteryInfo()` · `playVibration(…)`).
        /**
         * @brief 로컬 사용자 @p userIndex 의 패드 두 방아쇠에 적응형 효과(DualSense)를 겁니다. 돌려준 구독이 풀리면 끕니다 — 한 사용자에 여럿이 걸면 나중에 건 쪽의 효과다.
         * @details 효과는 다시 둘 때까지 패드에 남는 값이라, 거는 쪽이 끄기를 잊거나 떠나는 쪽의 끄기가 새로 건 효과를 지우지 않게 구독으로 든다(`claimMouseLock` 과 같은 까닭).
         *          로컬 멀티가 닫혔으면 사용자 0 이 모든 패드를 쓰므로 모든 패드에, 열렸으면 그 사용자와 짝지은 패드에 둔다. 짝 · 연결이 나중에 생겨도 `beginFrame` 이 맞춘다.
         *          UI 가 입력을 쥔 동안(모달 · 로딩, 커서를 바라는 메뉴 — `IInputCaptureQuery`)에는 끄고 놓으면 다시 건다. 게임이 멈춰 틱이 돌지 않아도 `beginFrame` 이 맞추므로 거는 쪽은 메뉴를 보지 않는다.
         *          창이 포커스를 잃은 동안은 끈다(진동도 그때 멈춘다). 배타 가상 입력 중에는 포커스를 보지 않고 걸되 실물 패드로는 내지 않는다. 적응형 방아쇠가 없는 패드는 값만 들고 장치에는 아무 일도 없다.
         */
        [[nodiscard]] Subscription claimTriggerEffects( uint32 userIndex, const GamepadTriggerEffect& left, const GamepadTriggerEffect& right );

        // ------------------------------------------------------------------------------
        // 7) 가상 입력(Virtual Input). 테스트, 시나리오, 입력 리플레이가 OS 이벤트와 같은 경로로 입력을 넣는다
        // ------------------------------------------------------------------------------
        /**
         * @brief 가상 입력 원천을 맨 위에 붙입니다. 돌려준 구독이 붙임의 주인이며, 풀리면 이 붙임과 그 위에 붙은 것을 모두 뗍니다.
         * @details 붙임은 쌓인다 — 맨 위 원천만 이벤트를 내고, 아래 원천은 멈췄다가 위가 떨어지면 다시 낸다. 덮은 쪽(재생)은 덮인 쪽(시나리오)보다 오래 살지 못한다.
         *          칸 하나를 덮어쓰면 먼저 붙인 쪽이 입력을 조용히 잃고, 자기 것이 아니라 떼지도 못해 덮은 쪽이 남는다.
         *          프레임 번호는 붙임마다 0 부터 세고 멈춘 동안에도 흐른다(그동안의 이벤트는 내지 않는다 — 시나리오 시각과 어긋나지 않게).
         *          붙이는 순간 모든 장치 상태를 지운다. 사람이 누르고 있던 키가 테스트의 첫 프레임에 남지 않게 하기 위해서다. 뗄 때도 지운다(가상 키가 눌린 채 남지 않게).
         *          배타 모드면 붙어 있는 동안 OS 의 키, 마우스, 패드 이벤트와 패드 폴링, 창 포커스 이벤트, 커서 가두기와 가운데 되돌리기를 하지 않고,
         *          패드 연결은 가상 연결 이벤트가 정한다. 엔진 키보드 포커스(`claimKeyboardFocus`, 개발 콘솔)는 가상 키에도 그대로 적용된다.
         * @param source 빌려 쓰므로 떼기 전까지 살아 있어야 합니다(구독을 원천보다 뒤에 선언한다). 이미 붙은 원천이면 오류를 남기고 빈 구독을 돌려줍니다.
         * @param bResetState false 면 장치 상태를 지우지 않습니다. `ReplayRawInputTrack::seekTo` 로 만든 상태에서 이어 재생할 때 씁니다.
         */
        [[nodiscard]] Subscription attachVirtualInput( IVirtualInputSource& source, VirtualInputMode mode = VirtualInputMode::Exclusive, bool bResetState = true );
        /**
         * @brief 장치 상태를 지우고 @p source 를 배타로 붙여 @p listDeltaSecond 의 프레임을 바로 돌린 뒤, 만든 상태를 남기고 뗍니다(되감기 · 탐색).
         * @details 다시 만든 프레임은 실제 프레임이 아니므로 아래 붙임의 프레임 번호는 흐르지 않는다.
         */
        void runVirtualFrames( IVirtualInputSource& source, const vector<float32>& listDeltaSecond );
        bool isVirtualInputAttached() const { return _virtualInputs.getCount() > 0; }
        /** @brief @p source 가 붙어 있으면(위에 덮여 멈췄어도) true 입니다. */
        bool isVirtualInputAttached( const IVirtualInputSource& source ) const { return _virtualInputs.contains( source ); }
        /** @brief 지금 이벤트를 내는(맨 위) 원천입니다. 없으면 nullptr 입니다. */
        IVirtualInputSource* findTopVirtualInput() const { return _virtualInputs.findTop(); }
        /** @brief 배타 가상 입력이 (위에 덮여 있더라도) 붙어 OS 입력을 무시하는 중이면 true 입니다 — 시나리오가 부른 혼합 재생이 그 시나리오의 배타를 풀지 않습니다. */
        bool isOSInputSuppressed() const;
        /**
         * @brief 무인 자동화(시나리오 `input="exclusive"`)가 사람의 마우스와 키보드 입력을 창 메시지 단계에서 버리게 합니다. 언리얼의 `-unattended` 와 같은 의미입니다.
         * @details `isOSInputSuppressed` 는 게임 입력(이 매니저의 장치)만 막는다. 이 표시는 그보다 앞 단계인 창 메시지 분배 셸과 에디터 UI(ImGui 플랫폼 백엔드의 커서 조회)까지 막는다.
         *          창 이벤트(닫기, 크기, 포커스)는 그대로 둔다. 배타 가상 입력이 붙어 있을 때만 켜지고, 맨 위 붙임에 적혀 그 붙임이 떨어질 때 꺼진다(위에 덮여 있는 동안에도 켜져 있다).
         *          입력 리플레이처럼 사람이 에디터를 계속 조작하는 배타 재생에서는 켜지 않는다.
         */
        void setOSDeviceInputBlocked( bool bBlocked );
        /** @brief 사람의 마우스, 키보드 이벤트를 버리는 중이면 true 입니다(`setOSDeviceInputBlocked`). */
        bool isOSDeviceInputBlocked() const;
        /** @brief 창 메시지 @p event 를 입력 계층 앞에서 버려야 하면 true 입니다. 버리는 중인 마우스와 키보드 이벤트가 해당합니다. */
        bool shouldDropNativeEvent( const NativeWindowEvent& event ) const;
        /** @brief 지금까지 OS 에서 받은 원시 마우스 이동 보고 수입니다(Win32 WM_INPUT, 이동 0 인 보고는 세지 않는다). 늘기만 한다 — 감시 값 `Input.RawMouseEvents`. */
        const DevCounter& getRawMouseEventCount() const { return _rawMouseEventCount; }
        /** @brief @p source 를 붙인 뒤 지난 `beginFrame` 횟수이며, 다음 `beginFrame` 의 프레임 번호입니다. 붙어 있지 않으면 0 입니다. */
        uint32 getVirtualFrameIndex( const IVirtualInputSource& source ) const;
        /** @brief 이번 `beginFrame` 이 장치에 적용한 원시 이벤트입니다(배타 가상 입력이면 가상 이벤트만). 입력 녹화가 읽으며, 다음 `beginFrame` 까지 유효합니다. */
        const vector<RawInputEvent>& getLastFrameEvents() const { return _listPolledEvent; }
        /** @brief 지금까지 `beginFrame` 을 부른 횟수입니다(프레임마다 한 번 읽는 쪽이 같은 프레임을 두 번 읽지 않게). */
        uint32 getBeginFrameCount() const { return _beginFrameCount; }

        // ------------------------------------------------------------------------------
        // 8) 플랫폼 네이티브 이벤트 처리와 접근성 제어
        // ------------------------------------------------------------------------------
        void processNativeEvent( const NativeWindowEvent& event );

    private:
        /** @brief 원시 이벤트를 낸 쪽입니다. 배타 가상 입력은 `Platform`(OS · 창)의 것만 버린다. */
        ENUM()
        enum class RawEventOrigin : uint8
        {
            Platform, ///< OS · 창이 낸 이벤트다(`postRawEvent` · `postRawEventAt` · 창 상태)
            EditorUI, ///< 에디터 UI 가 넘긴 이벤트다(`postEditorRawEvent` — OS 입력이 아니라 배타 가상 입력이 버리지 않는다)
        };

        /** @brief 원시 이벤트 큐의 칸 하나입니다 — 이벤트와 그것을 적용할 입력 프레임 번호(`postRawEventAt`) · 출처(`postEditorRawEvent`). 번호와 출처는 리플레이 파일에 쓰는 `RawInputEvent` 배치를 바꾸지 않게 칸에 둔다. */
        struct QueuedRawEvent
        {
            RawInputEvent  _event{};
            uint32         _inputFrame{ 0 };
            RawEventOrigin _origin{ RawEventOrigin::Platform };
        };

        /** @brief 이번 프레임에 눌린 컨트롤 하나와 그 순간입니다(`tryGetPressInstant`). */
        struct FramePress
        {
            InputKey          _slot{};
            InputPressInstant _instant{};
        };

        /** @brief 사용자 하나가 두 방아쇠에 건 효과입니다(`claimTriggerEffects`). */
        struct TriggerEffectClaim
        {
            static constexpr uint32 kTriggerCount = 2; ///< 왼쪽 · 오른쪽

            uint32               _userIndex{ 0 };
            GamepadTriggerEffect _arrEffect[kTriggerCount]{}; ///< `GamepadTrigger` 순서
        };

        /** @brief 건 것들에서 패드마다 방아쇠 효과를 다시 정해, 패드가 든 값과 다를 때만 둡니다. */
        void syncTriggerEffects();
        /** @brief 로컬 사용자 @p userIndex 가 패드 @p padIndex 를 쓰면 true 입니다. 로컬 멀티가 닫혔으면 사용자 0 이 모든 패드를 씁니다. */
        bool isUserGamepad( uint32 userIndex, uint32 padIndex ) const;

        /** @brief 쥔 것들에서 잠금 방식 · 커서 표시를 다시 정해 장치와 OS 에 맞춥니다. */
        void syncMouseLockClaims();

        /** @brief 모든 사용자의 맵에 건 레이어 하나입니다(`pushSharedLayer` · `enableSharedLayer`). */
        struct SharedLayer
        {
            hashed_string        _layer{};
            vector<Subscription> _listMapLayer{}; ///< 맵마다 건 구독(닫힌 사용자의 것은 무효다)
            bool                 _bStacked{ false };
            bool                 _bBlockLower{ false };
        };

        /** @brief 공유 레이어 @p shared 를 @p map 에 겁니다. */
        static void applySharedLayer( SharedLayer& shared, InputMap& map );
        /** @brief 공유 레이어를 지금 있는 모든 맵에 걸고 구독을 냅니다. */
        Subscription addSharedLayer( const hashed_string& layer, bool bStacked, bool bBlockLower );

        /** @brief @p source 를 맨 위에 쌓고 장치 상태 · 패드 세션 · 마우스 잠금을 맞춥니다. 이미 붙어 있으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool pushVirtualInput( IVirtualInputSource& source, VirtualInputMode mode, bool bResetState );
        /** @brief 붙임 @p index 와 그 위를 모두 뗍니다. 커서 잠금과 패드 세션을 남은 붙임에 맞춥니다. */
        void popVirtualInputs( size_t index, bool bResetState );
        /** @brief 키보드를 받는 쪽이 바뀌었습니다. 입력기 · 마우스 잠금을 맞춥니다. */
        void onKeyboardFocusChanged();
        /** @brief 붙임 @p id 의 구독이 풀렸습니다. */
        void releaseVirtualInput( uint64 id );

        void dispatchRawEvent( const RawInputEvent& rawEvent );
        /** @brief 누름 이벤트면 그 컨트롤의 이번 프레임 첫 누름 순간을 적습니다(적용하기 전에 부른다 — 시선 누적은 그 이벤트 앞까지다). */
        void recordFramePress( const RawInputEvent& rawEvent );
        /** @brief 큐에서 꺼낸 OS 이벤트 [0, @p osEventCount) 에 프레임 안 자리를 채웁니다. 창은 [지금 - @p deltaSeconds, 지금] 입니다. */
        void assignFrameFractions( size_t osEventCount, float32 deltaSeconds );
        /** @brief 가상 커서를 입력 맵의 `virtualCursor` 대로 켜고 끄고 스틱을 맞춥니다. 바뀔 때만 켜고 끕니다(켜고 끌 때 버튼 상태를 새로 잡는다). */
        void syncVirtualCursorToMap();
        /** @brief 로컬 멀티가 열렸으면 짝이 없는 사용자에게 연결된 패드를 짝짓고 맵에 알립니다(`beginFrame` · `openLocalUsers`). */
        void pairLocalUsers();
        /** @brief 모든 패드의 가상 세션을 켜거나 끕니다(배타 가상 입력이 붙고 뗄 때). */
        void setGamepadVirtualSession( bool bVirtual );
        /** @brief 종류마다 첫 장치를 대표 포인터(`_pKeyboard` · `_pMouse` · `_pTouch` · `_pGamepad`)로 다시 잡습니다. 장치 목록이 바뀔 때 부릅니다. */
        void cacheFirstDevices();

        // ------------------------------------------------------------------------------
        // 9) 플랫폼별 구현(Windows: InputSubsystemWin32.cpp, Linux: InputSubsystemX11.cpp, 리눅스 전용 서버: Headless/InputSubsystemHeadless.cpp)
        //    InputSubsystem.cpp 는 이 함수들을 부르기만 한다. 거기에 #ifdef 를 추가하지 말 것.
        // ------------------------------------------------------------------------------
        /** @brief 플랫폼별 게임패드 백엔드를 만들어 registerDevice() 로 등록합니다(Windows: XInput, Linux: 조이스틱 API). */
        void registerPlatformGamepads();
        /** @brief 엔진 입력 설정의 트리거 데드존 · 눌림 문턱을 패드에 넣습니다. 모든 패드는 `registerGamepadSlots` 로 만들어져 여기를 지난다. */
        void applyGamepadSettings( GamepadDevice& pad ) const;

        /**
         * @brief 게임패드 슬롯 네 개를 만들어 등록합니다. 플랫폼이 정하는 것은 패드가 드는 백엔드 타입뿐입니다.
         * @tparam BackendType 슬롯 번호를 받는 게임패드 백엔드입니다(`XInputGamepadBackend`, `LinuxGamepadBackend`). `void` 면 백엔드 없는 패드다(서버 · Android).
         * @param sharedArgs 슬롯 번호 뒤에 모든 슬롯의 백엔드 생성자로 넘기는 값입니다(슬롯들이 함께 드는 것 — Windows 의 `PadClaimTracker`).
         * @details 슬롯 수(4), 0번을 편의 포인터로 잡는 것, 연결 콜백을 연결하는 것은 엔진 정책이므로 여기 한 곳에 둔다.
         *          플랫폼 파일마다 두면 한쪽만 고쳐서 그 플랫폼만 조용히 다르게 동작한다.
         */
        template <typename BackendType = void, typename... TSharedArgs>
        void registerGamepadSlots( const TSharedArgs&... sharedArgs )
        {
            for ( uint32 padIndex = 0; padIndex < kMaxGamepadSlot; ++padIndex )
            {
                unique_ptr<IGamepadBackend> pBackend;
                if constexpr ( std::is_void_v<BackendType> == false )
                    pBackend = make_unique<BackendType>( padIndex, sharedArgs... );
                unique_ptr<GamepadDevice> pGamepad = make_unique<GamepadDevice>( padIndex, std::move( pBackend ) );
                applyGamepadSettings( *pGamepad );
                // 0번은 편의 API(인자 없는 `getGamepad()`)가 쓰는 캐시다.
                if ( padIndex == 0 )
                    _pGamepad = pGamepad.get();

                registerDevice( std::move( pGamepad ) );
            }
        }
        /** @brief 커서 표시와 숨김을 OS 에 실제로 적용합니다. `syncMouseLock` 이 숨김 상태가 바뀔 때만 부릅니다(Win32 `ShowCursor` 는 카운터입니다). */
        void setCursorVisiblePlatform( bool bVisible );
        /** @brief 커서 모양(`_cursorShape`)을 OS 에 적용합니다(Win32 창 클래스 커서 + `SetCursor`, X11 `XDefineCursor`). 숨긴 동안에는 부르지 않습니다. */
        void applyCursorShapePlatform();
        /** @brief 게임이 포인터를 가질 수 있는 상태인지 반환합니다. 포커스가 있고, Alt 를 누르지 않았고, 키보드 포커스가 `Game` 이고, (잠금을 요청 중이면) 클릭으로 다시 잡았어야 합니다. */
        bool isPointerOwnedByGame() const;
        /** @brief 창 포커스가 바뀌었습니다(메시지를 받는 곳에서 부릅니다). 잃으면 잠금 재획득 표시와 Alt 상태도 지웁니다. */
        void onPlatformFocusChanged( bool bFocused );
        /**
         * @brief 클라이언트 영역에서 마우스 버튼 @p button 이 눌렸습니다. 포커스가 있으면 잠금을 다시 잡습니다(비클라이언트 클릭은 여기로 오지 않습니다).
         * @return 이 누름으로 잠금이 걸렸으면 true 입니다. 이 누름과 짝인 뗌은 게임에 넘기지 않습니다(`isMouseButtonConsumed`).
         */
        bool onPlatformPointerPressed( MouseButton button );
        /** @brief 마우스 버튼 @p button 이 떼어졌습니다. 삼킨 누름의 짝이면 true 를 반환하고 삼킴을 해제합니다. */
        bool onPlatformPointerReleased( MouseButton button );
        /** @brief 잠금을 다시 잡느라 삼킨 누름이 아직 떼어지지 않았는지 반환합니다(더블클릭도 그 버튼을 게임에 넘기지 않습니다). */
        bool isMouseButtonConsumed( MouseButton button ) const;
        /** @brief Alt 를 누르거나 뗐습니다. 누르는 동안 잠금을 쉽니다. */
        void onPlatformAltChanged( bool bHeld );
        /** @brief 창이 옮겨 준 키 하나를 큐에 넣습니다. 모르는 키는 버리고, Alt 면 잠금 상태를 갱신합니다(Win32 · X11 과 같은 규칙). 키 번호 → 엔진 키는 플랫폼 파일이 한다. */
        void postPlatformKey( Key key, bool bDown );
        /**
         * @brief 창이 `PlatformInputEvent` 로 낸 입력 중 플랫폼이 달라도 뜻이 같은 것(포커스 · 포인터 이동 · 들어옴 · 나감 · 버튼 · 휠 · 상대 이동)을 큐에 넣습니다.
         * @details 키 · 손가락 · 패드 종류는 번호의 뜻이 플랫폼마다라 부르는 쪽(웹 · Android · Wayland 의 `processNativeEvent`)이 맡는다 — 그 종류가 오면 아무것도 하지 않는다.
         */
        void postPlatformPointerInput( const PlatformInputEvent& input );
        /**
         * @brief 활성 창이 지금 OS 전경인지 플랫폼에 묻습니다. 창이 없으면(단위 테스트) 추적해 둔 값을 반환합니다.
         * @details 게임이 잠금을 처음 켜는 순간에 쓴다. 그때까지 포커스 메시지를 하나도 받지 못했을 수 있다(창이 처음부터 뒤에 떴을 때).
         */
        bool isWindowFocusedPlatform() const;
        /** @brief OS 잠금을 겁니다(Win32 `ClipCursor`, X11 `XGrabPointer`). `syncMouseLock` 만 부릅니다. */
        void applyMouseLockMode();
        /** @brief OS 잠금을 풉니다. */
        void releaseMouseLockMode();
        /** @brief 창이 못 하는 동작입니다. 처음 한 번만 오류로 알린다(`_unsupportedReportedMask` 의 비트 차례). */
        ENUM()
        enum class UnsupportedWindowFeature : uint8
        {
            PointerLock = 0,
            CursorShape,
            CursorVisible,
        };
        /** @brief @p feature 를 알린 것으로 표시합니다. 처음이면 true — 검사와 표시를 `fetch_or` 한 번으로 해 두 스레드가 동시에 와도 알림은 한 번이다. */
        bool markUnsupportedReported( UnsupportedWindowFeature feature );
        /**
         * @brief 가운데 고정 잠금이면, 창이 포커스를 가지고 있을 때 커서를 잠금 영역 가운데로 되돌립니다(beginFrame 끝의 플랫폼 훅).
         * @details 프레임마다 되돌린다. 포커스를 얻을 때나 창이 움직일 때만 옮기면 커서가 잠금 영역 가장자리에 닿아 더 돌지 않는다.
         */
        void recenterLockedCursorPlatform();
        /** @brief 큐에 넣습니다. 포커스나 포인터 진입 같은 창 상태 알림에 씁니다(입력이 아닙니다). */
        bool postWindowStateEvent( const RawInputEvent& rawEvent );
        /** @brief 시각을 적어 입력 프레임 @p inputFrame 의 칸으로 큐에 넣습니다. 큐가 차면 버린 수를 세고 false 입니다. */
        bool enqueueRawEvent( const RawInputEvent& rawEvent, uint32 inputFrame, RawEventOrigin origin );
        /** @brief 포커스가 `Game` 이 아닐 때 눌렀다가 지금은 뗀 키를 가림 목록에서 해제합니다(프레임 시작, 이벤트 적용 전). */
        void releaseCapturedKeys();
        /** @brief 개발 콘솔이 키보드를 쥔 동안 눌려 있는 패드 컨트롤을 가림 목록에 넣습니다(이벤트를 적용한 뒤). */
        void captureHeldGamepadControls();
        /** @brief 콘솔이 쥔 동안 눌렀다가 지금은 뗀 패드 컨트롤을 가림 목록에서 해제합니다(프레임 시작, 폴링 전). */
        void releaseCapturedGamepadControls();
        /** @brief 창이 배경일 때도 패드를 폴링할지 정합니다(`EngineConfig::_bBackgroundGamepadInput`). 끄면 포커스가 없는 동안 패드 장치를 폴링하지 않는다. */
        void setBackgroundGamepadInput( bool bAllowed ) { _bBackgroundGamepadInput = bAllowed ? SW_TRUE : SW_FALSE; }
        /** @brief 창이 포커스를 잃으면 모든 장치 입력 상태를 초기화하고 마우스 클리핑을 풉니다. */
        void onWindowFocusLost();
        /** @brief 등록된 모든 장치의 입력 상태(키, 버튼, 축)를 초기화합니다(리플레이 재동기화 등에 씁니다). */
        void resetAllDeviceState();
        FUNCTION( TestCallable )
        void unregisterDevice( IInputDevice* pDevice );
        /** @brief 장치를 등록하고 통합 맵을 만듭니다. 판정 문턱은 엔진 설정 `_input` 에서만 받는다(기본값으로 대신하지 않는다). */
        [[nodiscard]] FUNCTION( TestCallable )
        bool initialize( const InputSettings& settings );
        FUNCTION( TestCallable )
        void shutdown();
        /** @brief 패드를 이번 프레임에 폴링할지입니다 — 창이 포커스를 가졌거나 정책이 배경 입력을 허락하면 true 다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool canPollGamepad( bool bWindowFocused, bool bBackgroundAllowed ) { return bWindowFocused || bBackgroundAllowed; }
        /**
         * @brief 원시 이벤트를 입력 프레임 @p inputFrame 에 적용하도록 넣습니다. 그 번호의 `beginFrame`(이미 지났으면 다음 `beginFrame`)이 넣은 순서대로 적용합니다.
         * @details 에디터 UI 스레드 분리의 경계다 — 창 · ImGui 를 가진 스레드가 게임 뷰 입력을 다음 게임 프레임 번호로 넣으면
         *          스레드가 언제 돌든 같은 입력이 같은 게임 프레임에 닿는다(한 프레임 지연이 계약). 언리얼 `FDeferredWindowsMessage` 가 받은 스레드에서 수정 키 상태까지 값으로 떠 두고 나중에 처리하는 것과 같은 자리다.
         */
        FUNCTION( TestCallable )
        bool postRawEventAt( const RawInputEvent& rawEvent, uint32 inputFrame );
        /** @brief 지금 이벤트를 모으는 입력 프레임 번호입니다(1 부터). 다음 `beginFrame` 이 이 번호까지를 적용하고 하나 올린다. */
        FUNCTION( TestCallable )
        uint32 getCollectingInputFrame() const { return _collectingInputFrame.load( std::memory_order_acquire ); }
        FUNCTION( TestCallable )
        void registerDevice( unique_ptr<IInputDevice> pDevice );
        /**
         * @brief 조합 글을 큐에 넣습니다. 칸보다 길면 글자 경계에서 나누고 앞 조각에 이어짐(`_bTextContinued`)을 켠다 — 큐를 비울 때 이어 붙여 콜백은 온전한 글을 한 번 받는다.
         * @details 조합은 지금 상태 전체를 매번 다시 알린다 - 자르면 일본어 긴 변환이 위젯에서 끝이 잘려 보였다.
         */
        FUNCTION( TestCallable )
        void postTextComposition( string_view text );
        void onTextInput( string_view text );
        void onTextComposition( string_view text );
        /** @brief 잠금과 커서 숨김을 지금 상태(`isMouseLockActive`)에 맞춰 OS 에 다시 적용합니다. 창 크기나 위치가 바뀌면 부릅니다. */
        void syncMouseLock();
        /**
         * @brief OS 접근성 단축키(Windows 고정 · 토글 · 필터 키, X11 AccessX)를 끄고 끄기 전 상태를 이 관리자에 적어 둡니다. 이미 껐으면 아무것도 하지 않습니다.
         * @details 끄기 전 상태는 이 관리자의 칸이다(`_arrSavedAccessibilityFlags`) — 언리얼 `FWindowsApplication` 이 시작 때의 StickyKeys 를 멤버로 들고 내릴 때 되돌리는 것과 같다.
         */
        void disableWindowsAccessibilityShortcuts();
        /** @brief `disableWindowsAccessibilityShortcuts` 가 적어 둔 상태로 되돌립니다(포커스를 잃을 때와 `shutdown` 이 부른다). 끈 적이 없으면 아무것도 하지 않습니다. */
        void restoreWindowsAccessibilityShortcuts();

    private:
        static constexpr size_t kKeyboardFocusCount = kEnumCount<InputKeyboardFocus>;
        static constexpr size_t kKeyMaskWordCount   = ( kEnumCount<Key> + 63 ) / 64;

        static constexpr uint32                                 kRawEventQueueCapacity = 2048;
        ConcurrentQueue<QueuedRawEvent, kRawEventQueueCapacity> _queueRawEvent;                             /**< OS 와 폴러 스레드가 postRawEvent() 로 넣는 락프리 원시 이벤트 큐입니다. beginFrame() 이 매 프레임 비웁니다. */
        atomic<uint32>                                          _droppedRawEventCount;                      /**< 큐가 가득 차서 버린 원시 이벤트의 누적 개수입니다. beginFrame() 에서 요약 로그를 남기고 0 으로 초기화합니다. */
        atomic<uint32>                                          _collectingInputFrame;                      /**< 지금 이벤트를 모으는 입력 프레임 번호입니다(`getCollectingInputFrame`). beginFrame() 이 올린다. */
        atomic<uint32>                                          _unsupportedReportedMask;                   /**< 창이 못 하는 동작(포인터 묶기 · 커서 모양 · 커서 숨기기)을 이미 알린 비트입니다(X11 · Wayland — 처음 한 번만 오류로 알린다). */
        atomic<bool>                                            _bTrackingPointerLeave;                     /**< 포인터 이탈 알림(Win32 WM_MOUSELEAVE)을 요청해 둔 상태인지입니다. TrackMouseEvent 는 이탈을 한 번 알리고 풀린다. */
        vector<unique_ptr<IInputDevice>>                        _listDevice;                                /**< 등록된 모든 장치(키보드, 마우스, 게임패드 등)를 소유하는 목록입니다. */
        KeyboardDevice*                                         _pKeyboard;                                 /**< 편의 API 용 캐시 포인터입니다. 소유는 _listDevice 가 합니다. */
        MouseDevice*                                            _pMouse;                                    /**< 편의 API 용 캐시 포인터입니다. */
        TouchDevice*                                            _pTouch;                                    /**< 편의 API 용 캐시 포인터입니다. */
        GamepadDevice*                                          _pGamepad;                                  /**< 0번 게임패드 편의 API 용 캐시 포인터입니다(1~3번은 getGamepad(index) 로 조회). */
        unique_ptr<InputTriggerEvaluator>                       _pTriggerRules;                             /**< 엔진 설정 `_input` 으로 만든 판정 규칙입니다(`initialize`). 붙은 맵이 모두 이것으로 판정한다. */
        unique_ptr<InputMap>                                    _pInputMap;                                 /**< 이 InputSubsystem 에 연결된 기본 InputMap 인스턴스입니다. */
        vector<unique_ptr<InputMap>>                            _listUserMap;                               /**< 로컬 멀티의 사용자 1 부터의 입력 맵입니다(`openLocalUsers`). 닫혔으면 비었습니다. */
        vector<InputUserDevices>                                _listUserDevices;                           /**< 로컬 멀티의 사용자마다 짝지은 장치입니다(사용자 0 포함). 닫혔으면 비었습니다. */
        vector<uint32>                                          _listConnectedPad;                          /**< `pairLocalUsers` 가 프레임마다 연결된 패드 번호를 담는 버퍼입니다(재사용). */
        vector<RawInputEvent>                                   _listPolledEvent;                           /**< beginFrame() 에서 큐를 비워 담아 두는 임시 버퍼입니다(매 프레임 재사용). */
        vector<QueuedRawEvent>                                  _listQueuedEvent;                           /**< 큐에서 꺼낸 칸입니다 — 뒤 입력 프레임 번호가 붙은 칸은 그 프레임의 beginFrame() 까지 넣은 순서대로 남는다. */
        vector<FramePress>                                      _listFramePress;                            /**< 이번 프레임에 눌린 컨트롤마다 첫 누름 순간입니다(beginFrame 이 비우고 채운다). */
        float2                                                  _frameLookDelta;                            /**< 이번 프레임에 적용한 마우스 원시 이동량의 합입니다. */
        vector<FramePress>                                      _listHiddenFramePress;                      /**< `hideFrameEdges` 가 따로 둔 `_listFramePress` */
        float2                                                  _hiddenFrameLookDelta;                      /**< 따로 둔 `_frameLookDelta` */
        uint32                                                  _hiddenEdgeDepth;                           /**< 겹친 `hideFrameEdges` 수입니다. 0 이면 숨기지 않았다 */
        [[maybe_unused]] optional<int2>                         _lastRawMouseAbsolute;                      /**< 직전 절대 원시 마우스 보고의 화면 픽셀 좌표입니다(Win32 원격 데스크톱 · 가상 머신 — `Win32RawMouseUtil::readMotion`). 등록을 바꾸면 비운다. */
        int64                                                   _frameEndMicroseconds;                      /**< 이번 `beginFrame` 의 시각입니다(폴링한 누름의 순간). 녹화 파일에 저장하는 이벤트 시각(`RawInputEvent::_timeMicroseconds`)과 견주므로 그 단위로 든다. */
        VirtualCursor                                           _virtualCursor;                             /**< 패드 스틱으로 마우스 커서를 움직이는 가상 커서입니다. */
        InputViewRect                                           _gameView;                                  ///< 게임 화면의 창 안 사각형(`setGameViewRect`)
        uint32                                                  _beginFrameCount;                           /**< `beginFrame` 을 부른 횟수입니다. */
        InputGlyphStyle                                         _activeGlyphStyle;                          /**< 마지막으로 조작이 감지된 장치 종류입니다(UI 글리프 자동 전환용). */
        TextInputDelegate                                       _arrOnTextInput[kKeyboardFocusCount];       /**< 키보드 포커스 주인마다의 글자 콜백입니다. */
        TextInputDelegate                                       _arrOnTextComposition[kKeyboardFocusCount]; /**< 키보드 포커스 주인마다의 조합 중 글자 콜백입니다. */
        string                                                  _pendingComposition;                        /**< 이어지는 조합 조각(`_bTextContinued`)을 마지막 조각까지 모으는 글입니다. 큐를 비우는 스레드만 쓴다. */
        uint64                                                  _arrCapturedKeyMask[kKeyMaskWordCount];     /**< 포커스가 `Game` 이 아닐 때 눌려서 게임에 보이지 않게 가린 키입니다(뗀 다음 프레임에 해제). */
        uint32                                                  _arrCapturedGamepadMask[kMaxGamepadSlot];   /**< 개발 콘솔이 키보드를 쥔 동안 눌려서 게임에 보이지 않게 가린 패드 컨트롤입니다(비트는 `makeGamepadControlBit`). */
        uint32                                                  _arrSavedAccessibilityFlags[3];             /**< 접근성 단축키를 끄기 전의 OS 값입니다 — Windows 는 고정 · 토글 · 필터 키의 dwFlags, X11 은 [0] 에 XKB enabled_ctrls. */
        CursorShape                                             _cursorShape;                               /**< OS 커서 모양입니다(`setCursorShape`). */
        [[maybe_unused]] uint16                                 _pendingHighSurrogate;                      /**< 짝을 기다리는 서로게이트의 앞 반쪽입니다(Win32 WM_CHAR). 0 이면 없습니다. */
        uint8                                                   _consumedButtonMask;                        /**< 잠금을 다시 잡느라 삼킨, 아직 떼지 않은 마우스 버튼 비트입니다(`1 << MouseButton`). */
        uint8                                                   _bInitialized                    : 1;
        uint8                                                   _bWindowFocused                  : 1; /**< 창이 포커스를 가지고 있는지 나타냅니다(포커스 메시지로 갱신하며, 창 없는 테스트에서는 true). */
        uint8                                                   _bMouseLockEngaged               : 1; /**< 포커스를 잃은 뒤 클라이언트를 눌러 잠금을 다시 잡았는지 나타냅니다. */
        uint8                                                   _bAltHeld                        : 1; /**< Alt 를 누르고 있는지 나타냅니다(누르는 동안 잠금을 쉽니다). */
        uint8                                                   _bCursorHiddenApplied            : 1; /**< OS 커서를 숨겨 둔 상태인지 나타냅니다. `ShowCursor` 는 카운터라서 전이할 때만 부릅니다. */
        uint8                                                   _bNativeWindowFocused            : 1; /**< OS 창 자체가 포커스를 가졌는지입니다(X11 FocusIn/FocusOut) — 가운데 되돌리기를 건너뛸지 정한다. */
        uint8                                                   _bAccessibilityShortcutsDisabled : 1; /**< 접근성 단축키를 꺼 두었는지입니다(`_arrSavedAccessibilityFlags` 가 유효하다). */
        uint8                                                   _bBackgroundGamepadInput         : 1; /**< 배경에서도 패드를 폴링하는지입니다 — 엔진은 설정이 정한다(`initializeSubsystem`), 설정 없이 만든 단위 테스트는 켠 채로 시작한다. */
        DevCounter                                              _rawMouseEventCount;                  /**< OS 에서 받은 원시 마우스 이동 보고 수(`getRawMouseEventCount`) */
        // 아래는 구독을 내준다. 다른 멤버보다 먼저 닫히게 맨 끝에 둔다.
        InputClaimList<WindowPointerLock>  _mouseLocks;     /**< 마우스 잠금을 쥔 것들입니다(`claimMouseLock` — 뒤가 이긴다). */
        InputClaimList<TriggerEffectClaim> _triggerEffects; /**< 방아쇠 효과를 건 것들입니다(`claimTriggerEffects` — 한 사용자에서는 뒤가 이긴다). */
        InputClaimList<SharedLayer>        _sharedLayers;   /**< 모든 사용자의 맵에 건 레이어입니다. */
        KeyboardFocusClaims                _keyboardFocus;  /**< 키보드를 쥔 주인들입니다(`claimKeyboardFocus`). */
        VirtualInputStack                  _virtualInputs;  /**< 붙은 가상 입력입니다(`attachVirtualInput`). */

    private:
        SW_SUBSYSTEM_SLOT( InputSubsystem, Required, GameVisible );
    };
} // namespace sw
