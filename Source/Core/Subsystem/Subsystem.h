/**
 * @file Core/Subsystem/Subsystem.h
 * @brief 서브시스템의 계약입니다. 스스로 이름 · 의존 · 도는 호스트를 선언하고 초기화 · 종료를 구현합니다.
 * @details 언리얼 `USubsystem`(`Initialize` · `Deinitialize` · `InitializeDependency` · `ShouldCreateSubsystem`)과 같은 자리입니다. 순서는 손으로 적지 않습니다 —
 *          `SubsystemCollection` 이 선언된 의존으로 위상 정렬해(동점은 이름 순) 초기화하고, 역순으로 멈춘(stop) 뒤 역순으로 종료하고, 소멸도 그 역순입니다.
 *          초기화 · 종료 짝과 의존 순서는 엔진에 매인 개념이 아니라 Core 에 둔다 — Core 의 매니저(태스크 · 비동기 IO · 코덱 레지스트리)도 직접 상속한다.
 *          어떤 서브시스템이 있고 호스트 비트가 무엇을 뜻하는지(클라이언트 · 전용 서버)는 쓰는 쪽(엔진)이 정한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Memory/MemoryTag.h"

#include <type_traits>
#include <utility>

namespace sw
{
    /**
     * @brief 서브시스템이 도는 호스트 종류의 비트 마스크입니다. 비트의 뜻은 쓰는 쪽이 정한다(엔진은 `EngineSubsystemHost`).
     * @details `All` 은 모든 비트라, 호스트 종류를 늘려도 "어디서나 도는" 선언은 고치지 않는다.
     */
    enum class SubsystemHostMask : uint8
    {
        None = 0,
        All  = 0xFF,
    };

    class Subsystem;
    struct SubsystemSimulationRestoreContext;

    /** @brief 서브시스템 하나의 초기화 결과입니다. */
    enum class SubsystemInitResult : uint8
    {
        Succeeded,      ///< 다음 서브시스템으로 갑니다
        Failed,         ///< 기동을 멈춥니다. 이미 초기화한 서브시스템은 `shutdownAll` 이 역순으로 내립니다
        SkipDependents, ///< 이 서브시스템은 초기화됐지만, 이것에 (간접으로라도) 의존하는 서브시스템은 돌지 않습니다(헤드리스 작업)
    };

    /**
     * @brief 서브시스템이 든 상태의 수명입니다. 형식이 정하고 등록 줄(`SW_ENGINE_SUBSYSTEM` · `SW_MODULE_SUBSYSTEM` …)이 형식에서 읽는다(`kSubsystemLifetimeConsistent`).
     * @details 예전에는 엔진 서브시스템이 모두 프로세스 수명이라 떠 있는 자막 · 알림 · 재생 중인 소리 · 열린 화면이 게임을 다시 시작해도 남았고, 샐 때마다 하나씩 자동화 되돌리기로 등록했다.
     *          언리얼이 `UEngineSubsystem` 과 `UGameInstanceSubsystem` 을 형식으로 가르는 자리다. 여기서는 객체를 다시 만들지 않고 상태만 비운다 —
     *          서브시스템을 빌려 든 쪽(칸 · 다른 서브시스템)이 많고, 장치 · 구독처럼 게임을 넘어 남을 것과 한 객체에 있다.
     *          `GameInstance` 는 `Subsystem` 의 두 함수를 재정의하고 키 선언(`kSimulationState`)을 두어야 하며, `Process` 는 어느 것도 두면 안 된다(`kSubsystemLifetimeConsistent` — 등록 줄에서 컴파일 오류).
     */
    enum class SubsystemLifetime : uint8
    {
        Process,      ///< 게임을 다시 시작해도 남는다 — 종류 표 · 캐시 · 장치 · 주인이 스스로 빼는 등록 · 사용자 설정 · 도구 설정
        GameInstance, ///< 게임 인스턴스와 함께 사라진다 — 떠 있는 것 · 기다리는 것 · 쌓인 기록
    };

    /** @brief 게임 인스턴스의 수명 경계입니다(`Subsystem::resetGameInstanceState`). */
    enum class GameInstanceBoundary : uint8
    {
        Ended,    ///< 인스턴스가 끝났다(게임 다시 시작 · 타이틀 복귀 · PIE 멈춤) — 떠 있는 것을 비운다
        Starting, ///< 다음 인스턴스가 시작한다(게임 다시 시작 · PIE 시작) — 끝난 뒤에도 읽는 기록(비주얼 로그 · 추적)은 여기서 비운다(언리얼 Visual Logger 와 같다)
    };

    /**
     * @brief 서브시스템이 제 범위 밖의 모듈 서브시스템 범위에 보이는지입니다. 형식 상수 `kModuleVisibility` 로 서브시스템이 스스로 선언한다(`SubsystemCollection::addSubsystem` 이 칸에 옮긴다).
     * @details 호스트가 모듈에 넘기는 범위가 손 목록으로 빌려 걸던 자리다 — 목록에서 빠지면 모듈이 조용히 못 찾았다. 이 길로는 게임 모듈에 닿을 수 없다:
     *          게임 모듈에 보이는 것은 엔진 서브시스템 칸(`GameVisible`)과 모듈이 공개한 서브시스템(`SW_MODULE_SUBSYSTEM`)뿐이다 — 호스트 전용의 경계가 형식으로 선다.
     *          언리얼 `UEditorSubsystem`(에디터만 찾는 서브시스템)과 같은 자리다. 서브시스템이 드러낸 멤버(`SubsystemCollection::exposeMember`)도 그 멤버의 형식이 같은 상수로 선언한다
     *          (`kModuleVisibilityOf`) — 파일 감시 창구(`FileChangeWatcher`)가 드러낸 칸에 선언이 닿지 않아 에디터가 조용히 못 찾았다(에셋 핫 리로드 전체가 꺼졌다).
     */
    enum class SubsystemModuleVisibility : uint8
    {
        ScopeOnly,   ///< 제 범위(와 그 아래 범위)의 조회에만 보인다(기본)
        HostModules, ///< 호스트 모듈(에디터)의 서브시스템 범위에도 보인다 — 게임 모듈은 찾지 못한다(`ModuleRegistrationHostSubsystem::getHostModuleLocator`)
    };

    /** @brief 형식 @p T 가 선언한 노출입니다(`T::kModuleVisibility`). 선언하지 않았으면 `ScopeOnly` 다. */
    template <typename T, typename = void>
    inline constexpr SubsystemModuleVisibility kModuleVisibilityOf = SubsystemModuleVisibility::ScopeOnly;
    template <typename T>
    inline constexpr SubsystemModuleVisibility kModuleVisibilityOf<T, std::void_t<decltype( T::kModuleVisibility )>> = T::kModuleVisibility;

    /** @brief 서브시스템이 키에 상태를 싣는지와 그 까닭입니다(`SubsystemSimulationState`). */
    enum class SubsystemSimulationStateType : uint8
    {
        Snapshotted,  ///< 다음 틱을 바꾸는 상태를 들고 있어 키에 싣는다(형식이 `writeSimulationState` · `restoreSimulationState` 를 public 멤버로 둔다)
        Derived,      ///< 오브젝트 · 컴포넌트 · 설정에서 다시 짓는 파생(등록 목록 · 색인 · 캐시 · 구독)이라 스냅숏 복원으로 같아진다
        Presentation, ///< 그리기 · 소리 · 화면 · 진단 · 플랫폼 전용이라 다음 틱의 시뮬레이션 상태에 닿지 않는다
        Process,      ///< 선언하지 않은 프로세스 수명 서브시스템이다. 키에 들 수 없고, 고를 수도 없다(컬렉션이 선언을 붙이기 전의 값)
    };

    /**
     * @class SubsystemSimulationState
     * @brief 리플레이 · 되감기 키에 싣는지의 선언입니다. `snapshotted( 판 )` · `derived()` · `presentation()` 으로 만든다.
     * @details 씬 서브시스템(`SW_SCENE_SUBSYSTEM`)과 게임 인스턴스 수명 서브시스템(엔진 · 모듈 등록 줄의 `GameInstance`, `GameInstanceSubsystem` 파생)은
     *          형식 상수 `static constexpr SubsystemSimulationState kSimulationState` 로 고르고, 빠뜨리면 컴파일 오류다. 컬렉션이 넣을 때 그 값을 서브시스템에 붙인다.
     */
    class SubsystemSimulationState
    {
    public:
        static constexpr SubsystemSimulationState snapshotted( uint32 version ) { return SubsystemSimulationState{ SubsystemSimulationStateType::Snapshotted, version }; }
        static constexpr SubsystemSimulationState derived() { return SubsystemSimulationState{ SubsystemSimulationStateType::Derived, 0 }; }
        static constexpr SubsystemSimulationState presentation() { return SubsystemSimulationState{ SubsystemSimulationStateType::Presentation, 0 }; }

        constexpr bool isCarried() const { return _type == SubsystemSimulationStateType::Snapshotted; }
        /** @brief 덩이 판 번호입니다(`Snapshotted` 만). 바이트 모양을 바꾸면 올린다. 다른 판의 키는 복원이 거절한다. */
        constexpr uint32 getVersion() const { return _version; }

        /** @brief 선언이 @p TService 의 멤버와 맞으면 true 입니다(`snapshotted` 면 두 함수가 있고, 아니면 없다). 등록 줄과 컬렉션이 static_assert 로 본다. */
        template <typename TService>
        constexpr bool matches() const
        {
            return isCarried() == isDeclaredBy<TService>();
        }

        /** @brief 이 선언에 @p TService 의 쓰기 · 복원 함수를 찍은 사본입니다(`SubsystemCollection::add` 가 넣을 때 부른다). 두 함수를 두지 않은 형식은 그대로다. */
        template <typename TService>
        [[nodiscard]] SubsystemSimulationState linkTo() const;

        /** @brief @p subsystem 의 상태를 @p outBytes 에 씁니다(게임 스레드, 틱 밖). 씬 스냅숏이 싣지 않는, 다음 틱을 바꾸는 상태다. 뜰 수 없으면 오류를 남기고 false 이고, 찍히지 않은 선언도 false 다. */
        [[nodiscard]] bool write( const Subsystem& subsystem, vector<uint8>& outBytes ) const { return _pfnWrite != nullptr && _pfnWrite( subsystem, outBytes ); }
        /** @brief `write` 의 바이트로 @p subsystem 을 되돌립니다. 씬 스냅숏 복원 뒤에 불린다. 바이트가 깨졌으면 오류를 남기고 false 이고, 찍히지 않은 선언도 false 다. */
        [[nodiscard]] bool restore( Subsystem& subsystem, span<const uint8> bytes, const SubsystemSimulationRestoreContext& context ) const
        {
            return _pfnRestore != nullptr && _pfnRestore( subsystem, bytes, context );
        }

    private:
        friend struct SubsystemSimulationStateTestAccess; ///< 테스트만 비공개 멤버를 본다
        friend class Subsystem;

        using WriteFunction   = bool ( * )( const Subsystem&, vector<uint8>& );
        using RestoreFunction = bool ( * )( Subsystem&, span<const uint8>, const SubsystemSimulationRestoreContext& );

        constexpr SubsystemSimulationState( SubsystemSimulationStateType type, uint32 version )
            : _type{ type }
            , _version{ version }
            , _pfnWrite{ nullptr }
            , _pfnRestore{ nullptr }
        {
        }

        template <typename TService>
        static bool writeAs( const Subsystem& subsystem, vector<uint8>& outBytes );
        template <typename TService>
        static bool restoreAs( Subsystem& subsystem, span<const uint8> bytes, const SubsystemSimulationRestoreContext& context );

        /**
         * @brief @p TService 가 시뮬레이션 상태의 쓰기 · 복원(`writeSimulationState( vector<uint8>& ) const` · `restoreSimulationState( span<const uint8>, const SubsystemSimulationRestoreContext& )`)을
         *        public 멤버로 두었는지입니다. 둘 중 하나만 두었으면 컴파일 오류이고, 서브시스템이 아닌 형식은 false 다.
         * @details 기반 `Subsystem` 에는 이 두 함수가 없다(리플레이는 Core 의 개념이 아니라 가상 함수로 두지 않는다). 키를 읽는 쪽은 `linkTo` 가 찍은 함수 포인터로 부른다. 정의는 `Subsystem` 뒤에 둔다.
         */
        template <typename TService>
        static constexpr bool isDeclaredBy();

    private:
        SubsystemSimulationStateType _type;
        uint32                       _version;
        WriteFunction                _pfnWrite;   ///< `linkTo` 가 찍은 형식의 `writeSimulationState`(`Snapshotted` 만)
        RestoreFunction              _pfnRestore; ///< `linkTo` 가 찍은 형식의 `restoreSimulationState`(`Snapshotted` 만)
    };

    /**
     * @brief 기반이 파생에게 `kSimulationState` 선언을 강제하는 표지 형식입니다. 기반(`GameInstanceSubsystem`)이 `static constexpr SubsystemSimulationStateRequired kSimulationState{};` 를 두면
     *        같은 이름으로 가리지 않은 파생은 컬렉션에 넣을 때 컴파일 오류다(`SubsystemCollection::add`).
     */
    struct SubsystemSimulationStateRequired
    {
    };

    /**
     * @brief 도구 상태 칸(`ToolState<T>`, `Core/Subsystem/ToolState.h`)의 형식 없는 바탕입니다. 주인 서브시스템 목록에 걸려 `Subsystem::resetToolState` 가 시작 값으로 되돌린다.
     * @details 칸은 주인의 멤버라 주인보다 먼저 사라진다. 목록은 살아 있는 주인의 `resetToolState` 만 걷는다.
     */
    class ToolStateSlot
    {
    public:
        ToolStateSlot( const ToolStateSlot& )            = delete;
        ToolStateSlot& operator=( const ToolStateSlot& ) = delete;

        /** @brief 주인 @p owner 의 목록에 한 번 겁니다. 주인보다 먼저 만들어지는 칸(호스트가 만들어 넘기는 렌더러)이 주인을 받을 때 부른다. */
        void registerOwner( Subsystem& owner );

    protected:
        ToolStateSlot()
            : _pNextToolState{ nullptr }
            , _pOwner{ nullptr }
        {
        }
        ~ToolStateSlot() = default; // 칸은 주인의 멤버라 제 형식(final) 그대로 사라진다 — 기반 포인터로 지우지 않는다
        /** @brief 주인 목록에 걸렸으면 true 입니다. 걸리지 않은 칸에 도구가 쓰면 단언이다(되돌릴 길이 없다). */
        bool isRegistered() const { return _pOwner != nullptr; }

    private:
        friend struct ToolStateSlotTestAccess; ///< 테스트만 비공개 멤버를 본다
        friend class Subsystem;
        /** @brief 도구 층을 지워 시작 값으로 둡니다. */
        virtual void resetToStart() = 0;

    private:
        ToolStateSlot* _pNextToolState;
        Subsystem*     _pOwner; ///< 이 칸을 목록에 든 주인(`registerOwner`). 칸은 주인보다 먼저 사라져 떼지 않는다
    };

    /**
     * @class Subsystem
     * @brief 서브시스템입니다. `SubsystemCollection` 이 소유하고 의존 순서로 초기화 · 종료 · 소멸합니다.
     * @details - 이름은 다른 서브시스템의 의존 칸이 부르는 식별자입니다. 문자열 리터럴(프로세스 수명)을 돌려줍니다. 엔진 서브시스템은 클래스의
     *            `kSubsystemName` 상수로 두고 의존 칸은 그 상수를 가리킨다 — 철자가 틀리면 컴파일 오류다.
     *          - 의존은 먼저 서야 하는 서브시스템 이름들입니다. 모르는 이름 · 순환 · 호스트 어긋남은 정렬 오류입니다.
     *          - `initializeSubsystem` 은 백엔드 교체(`shutdownDependents` → `restartStopped`)로 다시 불릴 수 있습니다 — 이미 있는 것은 다시 씁니다.
     *          - 종료는 두 번 역순으로 돕니다. 먼저 `stopSubsystem`(종료 전 단계 — 새 일 받기를 멈추고 남은 일을 비운다)이 모두에 불리고,
     *            그다음 `shutdownSubsystem` 이 모두에 불립니다(언리얼의 PreExit 뒤 `Deinitialize`). 둘 다 초기화에 성공한 서브시스템에만,
     *            성공한 초기화 한 번마다 한 번씩 불립니다. 이때 다른 서브시스템은 아직 모두 살아 있습니다.
     *          - 소멸자는 모든 종료 뒤에 모든 서브시스템에(초기화하지 않았어도) 역순으로 불립니다.
     *          클래스가 따로 가진 `initialize( … )` · `shutdown()`(테스트가 자기 인스턴스로 쓰는 것)과 이름을 나눠, 컬렉션이 부르는 자리만 이 둘입니다.
     */
    class Subsystem
    {
    public:
        Subsystem()                              = default;
        virtual ~Subsystem()                     = default;
        Subsystem( const Subsystem& )            = delete;
        Subsystem& operator=( const Subsystem& ) = delete;

        /**
         * @brief 서브시스템을 세웁니다. 위상 순서로 불리고, 그동안 `getSubsystemMemoryTag` 가 걸립니다.
         * @details 세울 것이 없는 서브시스템이 많아 빈 기본값을 둔다(언리얼 `USubsystem::Initialize` · `Deinitialize` 도 빈 가상이다).
         */
        virtual SubsystemInitResult initializeSubsystem() { return SubsystemInitResult::Succeeded; }
        /**
         * @brief 종료 전 단계입니다 — 새 일 받기를 멈추고 남은 일을 비웁니다. 어느 `shutdownSubsystem` 보다도 먼저, 초기화에 성공한 것만 역순으로 불립니다.
         * @details 다른 서브시스템의 남은 일(완료 콜백)이 이 서브시스템을 부를 수 있으면 그 일을 여기서 비우고, 객체를 놓는 것은 `shutdownSubsystem` 에 둡니다.
         */
        virtual void stopSubsystem() {}
        /** @brief 세운 서브시스템을 내립니다. 모든 `stopSubsystem` 뒤에, 초기화에 성공한 것만 역순으로 불립니다. */
        virtual void shutdownSubsystem() {}

        /**
         * @brief 게임 인스턴스 수명의 상태를 비웁니다(`SubsystemLifetime::GameInstance` 만 재정의한다). 게임 스레드에서 초기화의 역순으로 불립니다.
         * @details 상태만 비운다 — 구독 · 등록은 건 쪽이 푼다. 타이틀 복귀 · PIE 에서는 게임 인스턴스와 씬이 아직 살아 있으므로, 남이 쥔 핸들은 세대로 무효가 되어야 한다.
         */
        virtual void resetGameInstanceState( GameInstanceBoundary /*boundary*/ ) {}
        /** @brief 지금 든 게임 인스턴스 상태의 이름입니다(`"queued subtitles"`). 비었으면 nullptr 입니다. `resetGameInstanceState` 가 비우는 것과 같은 것을 본다(개발의 누수 검사가 이름을 댄다). */
        virtual const utf8* findGameInstanceStateName() const { return nullptr; }
        /**
         * @brief 디버그 도구(에디터 창 · 콘솔 명령)가 바꾼 프로세스 수명 값을 시작 값으로 되돌립니다. 이 서브시스템의 `ToolState` 칸을 모두 걷는다.
         * @details 게임을 다시 시작해도 남는 값이라 `resetGameInstanceState` 는 건드리지 않는다. 자동화 체인이 단계 사이에 모든 서브시스템에 부른다.
         *          가상 재정의가 아니다: 도구 상태를 `ToolState` 로 쥐면 되돌리기가 따라오고, 재정의를 빠뜨려 새는 길이 없다(언리얼 콘솔 변수가 SetBy 층을 지워 아래 층 값으로 돌아가는 것과 같은 자리).
         *          전역 변수 · 사용자 설정은 세션이 따로 되돌린다.
         */
        void resetToolState()
        {
            for ( ToolStateSlot* pSlot = _pFirstToolState; pSlot != nullptr; pSlot = pSlot->_pNextToolState )
            {
                pSlot->resetToStart();
            }
        }

        /** @brief 이름입니다(의존 칸이 부르는 식별자, 문자열 리터럴). */
        virtual const utf8* getSubsystemName() const = 0;
        /** @brief 먼저 서야 하는 서브시스템 이름들입니다(없으면 빈 구간). 배열은 프로세스 수명이어야 합니다(`static constexpr`). */
        virtual span<const utf8* const> getSubsystemDependencies() const { return {}; }
        /**
         * @brief 이 서브시스템 뒤에 서야 하는 서브시스템 이름들입니다(그들이 이것에 의존한다 — 역방향 의존). 목록에 없는 이름은 건너뜁니다.
         * @details 이름 상수는 층을 따라 아래로만 include 된다. 그래서 낮은 층의 서브시스템(비동기 IO · 오디오 · 입력)이 높은 층의 것(모듈 라이브러리)보다
         *          늦게 서야 하면, 높은 층 쪽이 이 칸에 낮은 층의 이름을 적는다. 그 호스트에 없는 이름은 순서에 영향이 없다(선택 의존).
         */
        virtual span<const utf8* const> getSubsystemDependents() const { return {}; }
        /** @brief 이 서브시스템이 도는 호스트 종류입니다. 호스트마다 그 의존도 돌아야 합니다(정렬이 검사). */
        virtual SubsystemHostMask getSubsystemHost() const { return SubsystemHostMask::All; }
        /**
         * @brief 이 서브시스템이 할당하는 메모리의 용도입니다. 만드는 동안(`SubsystemCollection::emplaceSubsystem`) · 초기화 · 재시작을 부르는 동안 이 태그가 걸립니다.
         * @details 값은 형식 상수 `kSubsystemMemoryTag` 하나고 `SW_SUBSYSTEM_NAME` 의 둘째 인자가 정한다 — 컬렉션에 넣을 때 그 형식의 값을 붙인다(`SubsystemCollection::add`).
         *          기반에는 기본값이 없다. 용도를 적지 않은 형식이 조용히 EngineMisc 로 세지 않고 컴파일 오류가 되게 한다.
         */
        MemoryTag getSubsystemMemoryTag() const { return _memoryTag; }
        /** @brief 기본은 제 범위에만 보인다. 에디터가 찾는 호스트 서브시스템이 `static constexpr SubsystemModuleVisibility kModuleVisibility = SubsystemModuleVisibility::HostModules;` 로 가린다. */
        static constexpr SubsystemModuleVisibility kModuleVisibility = SubsystemModuleVisibility::ScopeOnly;
        /** @brief 컬렉션이 넣을 때 붙인 형식의 `kSimulationState` 입니다. 선언하지 않은 형식(프로세스 수명)은 `Process` 종류다. 키가 엔진 · 게임 범위를 걸을 때 읽는다. */
        SubsystemSimulationState getSimulationState() const { return _simulationState; }

        /** @brief 두 마스크가 한 비트라도 겹치면 true 입니다(이 호스트에서 도는가). */
        static constexpr bool overlapsHostMask( SubsystemHostMask lhs, SubsystemHostMask rhs )
        {
            return ( static_cast<uint8>( lhs ) & static_cast<uint8>( rhs ) ) != 0;
        }

    protected:
        /** @brief 한 형식이 여러 용도를 맡는 서브시스템(`DelegateSubsystem`)이 인스턴스의 할당 용도를 정합니다. 형식 상수 `kSubsystemMemoryTag` 보다 앞선다. */
        explicit Subsystem( MemoryTag memoryTag )
            : _memoryTag{ memoryTag }
        {
        }

    private:
        friend class SubsystemCollection;
        friend class ToolStateSlot;
        MemoryTag                _memoryTag{ MemoryTag::Unknown };                             ///< 컬렉션이 넣을 때 붙인 형식의 `kSubsystemMemoryTag`(붙이기 전에는 Unknown)
        ToolStateSlot*           _pFirstToolState{ nullptr };                                  ///< 도구 상태 칸 목록(`ToolStateSlot::registerOwner`)
        SubsystemSimulationState _simulationState{ SubsystemSimulationStateType::Process, 0 }; ///< 컬렉션이 넣을 때 붙인 형식의 `kSimulationState`
    };

/**
 * @brief 서브시스템 이름 상수 `kSubsystemName`(의존 칸이 가리킨다)과 그것을 돌려주는 `getSubsystemName` 재정의, 할당 용도 `kSubsystemMemoryTag` 를 한 줄로 적습니다. 클래스의 public 구역에 둔다.
 * @details 이름을 상수와 접근자로 두 번 적던 것을 하나로 모은다. 실행 중에 이름을 받는 형식(`DelegateSubsystem`)은 접근자를 손으로 재정의하고 용도 상수를 따로 적는다.
 * @param Tag 만들기 · 초기화 · 재시작이 할당하는 용도(`MemoryTag::…`)입니다(`Subsystem::getSubsystemMemoryTag`).
 */
#define SW_SUBSYSTEM_NAME( Name, Tag )                                 \
    static constexpr const ::utf8*   kSubsystemName      = Name;       \
    static constexpr ::sw::MemoryTag kSubsystemMemoryTag = Tag;        \
    const ::utf8*                    getSubsystemName() const override \
    {                                                                  \
        return kSubsystemName;                                         \
    }                                                                  \
    static_assert( true, "SW_SUBSYSTEM_NAME 뒤에는 세미콜론을 둔다" )

    inline void ToolStateSlot::registerOwner( Subsystem& owner )
    {
        if ( _pOwner != nullptr )
            return; // 두 번 걸면 목록이 고리가 된다
        _pNextToolState        = owner._pFirstToolState;
        owner._pFirstToolState = this;
        _pOwner                = &owner;
    }

    /** @brief 형식 @p T 가 `writeSimulationState( vector<uint8>& ) const` 를 public 멤버로 두었는지입니다(상속받은 것도 센다). */
    template <typename T, typename = void>
    inline constexpr bool kHasWriteSimulationState = false;
    template <typename T>
    inline constexpr bool kHasWriteSimulationState<T, std::void_t<decltype( static_cast<bool>( std::declval<const T&>().writeSimulationState( std::declval<vector<uint8>&>() ) ) )>> = true;

    /** @brief 형식 @p T 가 `restoreSimulationState( span<const uint8>, const SubsystemSimulationRestoreContext& )` 를 public 멤버로 두었는지입니다(상속받은 것도 센다). */
    template <typename T, typename = void>
    inline constexpr bool kHasRestoreSimulationState = false;
    template <typename T>
    inline constexpr bool kHasRestoreSimulationState<T, std::void_t<decltype( static_cast<bool>( std::declval<T&>().restoreSimulationState( std::declval<span<const uint8>>(), std::declval<const SubsystemSimulationRestoreContext&>() ) ) )>> = true;

    template <typename TService>
    constexpr bool SubsystemSimulationState::isDeclaredBy()
    {
        if constexpr ( std::is_base_of_v<Subsystem, TService> )
        {
            static_assert( kHasWriteSimulationState<TService> == kHasRestoreSimulationState<TService>, "A subsystem that writes a simulation state must also restore it (and the other way round)" );
            return kHasWriteSimulationState<TService>;
        }
        else
        {
            return false;
        }
    }

    template <typename TService>
    bool SubsystemSimulationState::writeAs( const Subsystem& subsystem, vector<uint8>& outBytes )
    {
        return static_cast<const TService&>( subsystem ).writeSimulationState( outBytes );
    }

    template <typename TService>
    bool SubsystemSimulationState::restoreAs( Subsystem& subsystem, span<const uint8> bytes, const SubsystemSimulationRestoreContext& context )
    {
        return static_cast<TService&>( subsystem ).restoreSimulationState( bytes, context );
    }

    template <typename TService>
    SubsystemSimulationState SubsystemSimulationState::linkTo() const
    {
        SubsystemSimulationState bound = *this;
        if constexpr ( isDeclaredBy<TService>() )
        {
            bound._pfnWrite   = &writeAs<TService>;
            bound._pfnRestore = &restoreAs<TService>;
        }
        return bound;
    }

    /** @brief 형식 @p T 가 `kSimulationState` 를 선언했는지입니다. 기반의 표지(`SubsystemSimulationStateRequired`)만 물려받았으면 false 다. */
    template <typename T, typename = void>
    inline constexpr bool kSubsystemSimulationStateDeclared = false;
    template <typename T>
    inline constexpr bool kSubsystemSimulationStateDeclared<T, std::void_t<decltype( T::kSimulationState )>> =
        std::is_same_v<std::decay_t<decltype( T::kSimulationState )>, SubsystemSimulationState>;

    /** @brief 기반이 선언을 강제했는데(`SubsystemSimulationStateRequired`) @p T 가 가리지 않았으면 true 입니다. */
    template <typename T, typename = void>
    inline constexpr bool kSubsystemSimulationStateMissing = false;
    template <typename T>
    inline constexpr bool kSubsystemSimulationStateMissing<T, std::void_t<decltype( T::kSimulationState )>> =
        std::is_same_v<std::decay_t<decltype( T::kSimulationState )>, SubsystemSimulationStateRequired>;

    /** @brief 형식 @p T 가 재정의한 게임 인스턴스 상태 함수의 수입니다(0 ~ 2). 서브시스템이 아닌 형식(인터페이스만 거는 등록 줄)은 0 이다. */
    template <typename T, typename = void>
    inline constexpr uint32 kGameInstanceStateOverrideCount = 0;
    template <typename T>
    inline constexpr uint32 kGameInstanceStateOverrideCount<T, std::enable_if_t<std::is_base_of_v<Subsystem, T>>> =
        ( std::is_same_v<decltype( &T::resetGameInstanceState ), decltype( &Subsystem::resetGameInstanceState )> ? 0u : 1u ) +
        ( std::is_same_v<decltype( &T::findGameInstanceStateName ), decltype( &Subsystem::findGameInstanceStateName )> ? 0u : 1u );

    /**
     * @brief 등록 줄이 고른 수명과 형식이 맞으면 true 입니다. `GameInstance` 는 두 함수를 재정의하고 `kSimulationState` 를 선언한다.
     *        `Process` 는 하나도 재정의하지 않고 선언도 없으며, 키에 싣지도 않는다(게임을 다시 시작해도 남는 상태는 결정적 시뮬레이션이 읽을 수 없다).
     */
    template <typename T, SubsystemLifetime lifetime>
    inline constexpr bool kSubsystemLifetimeMatches =
        lifetime == SubsystemLifetime::GameInstance // NOLINT(google-readability-casting, modernize-avoid-c-style-cast): 오탐 — 변수 템플릿 인스턴스에서 열거 형식 인자가 `(SubsystemLifetime)n` 으로 펼쳐진 것을 C 캐스트로 본다
            ? (kGameInstanceStateOverrideCount<T> == 2u && kSubsystemSimulationStateDeclared<T>)
            : ( kGameInstanceStateOverrideCount<T> == 0u && kSubsystemSimulationStateDeclared<T> == false && kHasWriteSimulationState<T> == false && kHasRestoreSimulationState<T> == false );

    /**
     * @brief 형식 @p T 의 수명 선언이 앞뒤가 맞으면 true 입니다. 등록 줄은 수명을 적지 않고 형식에서 읽는다 — 키 선언(`kSimulationState`)이 있으면 `GameInstance`, 없으면 `Process` 다.
     * @details 등록 줄이 수명을 따로 적으면 형식과 같은 사실을 두 번 적게 된다(언리얼도 `UGameInstanceSubsystem` 처럼 형식이 수명을 정한다).
     */
    template <typename T>
    inline constexpr bool kSubsystemLifetimeConsistent =
                              kSubsystemLifetimeMatches < T,
                          kSubsystemSimulationStateDeclared<T> ? SubsystemLifetime::GameInstance : SubsystemLifetime::Process > ;
} // namespace sw
