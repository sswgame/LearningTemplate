/**
 * @file AutomationWatchRegistration.h
 * @brief 자동화 감시 값의 등록 창구입니다. 게임 · 키트의 `Dev/` 와 개발 도구 · 에디터가 .cpp 에 `SW_AUTOMATION_WATCH` 한 줄로 등록합니다.
 * @details 등록 항목 · 등록 목록 · 등록 매크로를 둔다. 값 형식은 `AutomationWatchValue.h`,
 *          질의 · 대상 고르기 · 읽기(`AutomationWatchQuery` · `AutomationTarget` · `AutomationWatchRegistry`)는 `AutomationWatchRegistry.h` 에 있다.
 *          배포는 EngineDev 를 짓지 않으므로 배포 TU 는 이 헤더를 쓸 수 없다(`SW_DEV_ENGINE_API` 가 없어 선언에서 멈춘다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/SourcePathUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchValue.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 감시 값 · 시나리오 단계가 무엇을 따라 읽는가입니다. 등록 매크로(`SW_AUTOMATION_WATCH` 계열 · `SW_AUTOMATION_STEP`)의 마지막 인자(`Simulation` · `HostFrame` · `Render` · `DrawnFrame`)로 꼭 적는다. 빠뜨리면 매크로 인자 수가 맞지 않아 컴파일되지 않는다.
     * @details `<WaitUntil>` 은 `Simulation` · `HostFrame` 감시 값을 그리지 않는 프레임(`FrameSkipSubsystem`, `<AdvanceSimulation>` 과 같은 길)으로 기다리고, `Render` · `DrawnFrame` 감시 값만 그리며 기다린다(`AutomationWatchRegistration::needsDrawnFrame`).
     *          뒤에 `Render` 단계가 있어도 그리며 기다린다(`AutomationRunner::canWaitWithoutDrawing`).
     *          그리지 않는 프레임에도 게임 스레드 프레임(입력 · 씬 틱 · UI 레이아웃 · ImGui 프레임 · 패킷 짓기의 LOD · 그려진 화면비)은 그대로 돈다. 렌더 스레드가 패스를 기록하거나 GPU 가 돌아야
     *          바뀌는 것(GPU 판독 · 시간 · 정착 · 그린 프레임 수 · 컬링 통계 · 글리프 배치 · 미리보기 장면 · 굽기 · 화면과 창 캡처 · 뷰포트 고르기)을 읽으면 `Render` 다. 애매하면 `Render` 로 둔다.
     *          런타임 UI 갱신 · 패킷 짓기처럼 호스트 프레임마다 한 번 도는 것이 바꾸는 값은 `HostFrame` 이다. 한 프레임에 게임 걸음을 여럿 묶어도 값이 빨리 서지 않아 그 대기에는 배속을 걸지 않는다.
     *          그려야 바뀌지만 CPU 가 셈해 백엔드마다 같은 값(그린 프레임이 남긴 로그 줄 수 · 에디터 뷰가 모은 선분 수 · UI 배치 결과)은 `DrawnFrame` 이다. 기다리는 법은 `Render` 와 같고,
     *          체인의 백엔드 나누기(`AutomationPerBackend::assignScenarios`)는 `Render` 를 백엔드 판정으로 세고 `DrawnFrame` 은 이름 묶음이 렌더 것이어도 세지 않는다 — 두 뜻을 `Render` 하나에 두던 때는 `Log.Count` 한 줄이 게임 규칙 시나리오를 네 백엔드에 올렸다.
     *          `DrawnFrame` 값으로 렌더러 · GPU 가 남긴 것을 판정하는 시나리오는 그 백엔드 값(`Render` 감시 값 · `RHI.*` · `GPU.*`)을 함께 읽어 모든 백엔드에서 돈다.
     *          언리얼 Automation 의 latent command 는 모두 그리는 틱에서 돌고 Gauntlet · 기능 테스트는 `-nullrhi` 로 통째로 그리지 않는다. 여기서는 등록마다 고른다.
     */
    ENUM()
    enum class AutomationReadSource : uint8
    {
        Simulation, ///< 게임 상태 · 컴포넌트 값 · 이벤트 · 입력 · 바깥 일(파일 · 프로세스)
        HostFrame,  ///< 호스트 프레임마다 한 번 도는 런타임 UI · 패킷 짓기가 바꾸는 값(그리지 않아도 바뀐다)
        Render,     ///< 렌더 스레드 · GPU 가 낸 것(그린 화면 포함) — 백엔드마다 다를 수 있다
        DrawnFrame, ///< 그린 프레임에서만 바뀌지만 CPU 가 셈해 백엔드마다 같은 값
    };

    class AutomationWatchQuery;
    class GameObjectManager;
    class SceneIterationKey;

    /** @brief 감시 값 함수입니다. 활성 씬의 오브젝트 매니저(없으면 nullptr)를 받아 값을 씁니다. 값을 낼 수 없으면(대상 없음) false 입니다. 게임 스레드에서 부릅니다. */
    using AutomationWatchFunction = bool ( * )( const GameObjectManager* pManager, AutomationWatchValue& outValue );
    /** @brief 씬을 도는 감시 값 함수입니다(`SW_AUTOMATION_SCENE_WATCH`). 레지스트리가 순회 열쇠를 넘긴다 — 틱 코드는 열쇠가 없다(`SceneIterationKey`). */
    using AutomationSceneWatchFunction = bool ( * )( const SceneIterationKey& key, const GameObjectManager* pManager, AutomationWatchValue& outValue );
    /**
     * @brief 벽시계 감시 값의 활동 수 함수입니다(`SW_AUTOMATION_WALL_WATCH`). 따르는 바깥 일이 나아가면 바뀌는 수(읽은 바이트 · 남은 일 수 · 받은 출력 줄 수)를 냅니다.
     * @details `<WaitUntil timeoutWall>` 는 이 수가 `Config/Dev/DevConfig.json:_scenarioRun` 의 `_stallWall` 동안 그대로면 `WaitStalled` 로 진다. 게임 스레드에서 프레임마다 부른다 — 비싼 훑기를 하지 않는다.
     */
    using AutomationWatchActivityFunction = uint64 ( * )( const GameObjectManager* pManager );
    /**
     * @brief 질의 감시 값 함수입니다. 값을 낼 수 없으면 false 이며 @p outValue 의 글에 이유를 적을 수 있습니다(실패 보고에 실린다). 게임 스레드에서 부릅니다.
     * @details 질의 감시 값을 적는 .cpp 는 질의 형식의 정의(`AutomationWatchRegistry.h`)를 include 한다.
     */
    using AutomationQueryWatchFunction = bool ( * )( const AutomationWatchQuery& query, AutomationWatchValue& outValue );
    struct AutomationWatchRegistration;
    /**
     * @brief 등록 항목 자신을 받는 감시 값 함수입니다. 실행 중에 지은 항목(반사 감시 값 `FUNCTION( Watch )`)이 쓴다 — 어느 함수를 읽는지는 항목의 `_pContext` 가 든다.
     * @details 정적 등록 줄의 함수 포인터는 상태가 없어 항목 하나에 함수 하나를 따로 적는다. 반사 함수마다 C++ 함수를 지을 수 없으므로 항목이 문맥을 들고 함수 하나가 받는다.
     */
    using AutomationBoundWatchFunction = bool ( * )( const AutomationWatchRegistration& registration, const AutomationWatchQuery& query, AutomationWatchValue& outValue );

    /** @brief 감시 값 getter 의 주인 형식입니다(`AutomationWatchUtil::tryGetSceneSubsystemValue` 가 그 서브시스템을 찾는다). */
    template <typename TGetter>
    struct AutomationGetterOwner;
    template <typename TOwner, typename TValue>
    struct AutomationGetterOwner<TValue ( TOwner::* )() const>
    {
        using Type = TOwner;
    };
    template <typename TOwner, typename TValue>
    struct AutomationGetterOwner<TValue ( TOwner::* )() const noexcept>
    {
        using Type = TOwner;
    };

    /** @brief 감시 값 등록 줄이 넘기는 공용 읽기 함수입니다. */
    struct AutomationWatchUtil
    {
        /**
         * @brief 값 그 자체가 활동 수인 벽시계 감시 값(남은 일 수 · 캐시 바이트 · 그린 프레임 수)의 활동 수 함수입니다. 값을 못 내면 0 입니다.
         * @details 활동 수를 따로 셈하는 함수를 두면 감시 값과 같은 읽기를 두 번 적는다 — 등록 줄이 `&readValueAsActivity<&감시 값 함수>` 를 넘긴다.
         */
        template <bool ( *kRead )( const GameObjectManager*, float64& )>
        [[nodiscard]] static uint64 readValueAsActivity( const GameObjectManager* pManager )
        {
            float64 value = 0.0;
            return kRead( pManager, value ) ? static_cast<uint64>( value ) : 0u;
        }

        /**
         * @brief 프로파일러 구간 @p pScopeName 의 마지막 프레임 시간(@p bPeak 면 측정 창의 p100)을 밀리초로 냅니다. 프로파일러가 없거나 꺼져 있으면 값이 없습니다.
         * @details p100 은 분포의 칸 아래 끝이다(약 12% 안, `FrameProfilerSubsystem::getPercentileNanos`). 마지막 프레임 값은 구간이 돈 프레임이 지나면 0 이다.
         */
        [[nodiscard]] SW_DEV_ENGINE_API static bool tryGetScopeMilliseconds( const utf8* pScopeName, bool bPeak, float64& outValue );

        /**
         * @brief 엔진 카운터 @p TCounter 의 `read()` 를 활동 수로 냅니다.
         * @details GPU 가 프레임을 넘겨야 오는 값의 벽시계 감시 값은 `RenderPresentCounter` 를 넘긴다. 형식을 받으므로 이 헤더(서버 빌드에도 든다)가 렌더러 헤더를 끌어오지 않는다.
         */
        template <typename TCounter>
        [[nodiscard]] static uint64 readCounterActivity( const GameObjectManager* /*pManager*/ )
        {
            return TCounter::read();
        }

        /** @brief 값 하나를 감시 값의 수로 바꿉니다. bool 은 1 · 0, 원자 값은 읽은 값, 셈 형식(`get()` 을 가진 것)은 그 값입니다. */
        template <typename TValue>
        [[nodiscard]] static float64 toWatchNumber( const TValue& value )
        {
            if constexpr ( std::is_same_v<TValue, bool> )
                return value ? 1.0 : 0.0;
            else if constexpr ( std::is_convertible_v<const TValue&, float64> )
                return static_cast<float64>( value );
            else
                return static_cast<float64>( value.get() );
        }

        /** @brief 씬 서브시스템 getter 하나를 읽는 감시 값 함수입니다. 등록 줄이 `&tryGetSceneSubsystemValue<&AnimationSubsystem::getSkeletalMeshCount>` 를 넘긴다. 씬이 없으면 값이 없다. */
        template <auto kGetter, typename TManager = GameObjectManager>
        [[nodiscard]] static bool tryGetSceneSubsystemValue( const TManager* pManager, float64& outValue )
        {
            using TSubsystem = typename AutomationGetterOwner<decltype( kGetter )>::Type;
            // `ISceneSubsystem` 의 정적 멤버. 에디터 창 View 가 이 헤더를 읽어 씬 헤더를 끌어오지 못하므로(`EditorLayers.toml` panelViewGuard) 파생 형식으로 부른다
            const TSubsystem* const pSubsystem = TSubsystem::template findSceneSubsystem<TSubsystem>( pManager );
            if ( pSubsystem == nullptr )
                return false;
            outValue = toWatchNumber( ( pSubsystem->*kGetter )() );
            return true;
        }

        /**
         * @brief 씬 서브시스템의 칸 하나를 읽는 감시 값 함수입니다. 감시 값만 읽는 칸에 getter 를 두지 않는다. 씬이 없으면 값이 없다.
         * @details @p kField 는 등록하는 .cpp 의 `ReflectedField` 상수 주소다(`&tryGetSceneSubsystemField<&kActiveMeshCount>`).
         */
        template <auto kField, typename TManager = GameObjectManager>
        [[nodiscard]] static bool tryGetSceneSubsystemField( const TManager* pManager, float64& outValue )
        {
            using TField                       = std::remove_cv_t<std::remove_pointer_t<decltype( kField )>>;
            using TSubsystem                   = typename TField::Object;
            const TSubsystem* const pSubsystem = TSubsystem::template findSceneSubsystem<TSubsystem>( pManager );
            if ( pSubsystem == nullptr )
                return false;
            if constexpr ( std::is_same_v<typename TField::Value, bool> )
                outValue = toWatchNumber( kField->read( *pSubsystem ) ); // 비트 필드는 참조로 못 읽는다
            else
                outValue = toWatchNumber( kField->readReference( *pSubsystem ) );
            return true;
        }
    };

    /** @brief 감시 값이 오브젝트 하나를 기준 오브젝트(시나리오가 고른 오브젝트 · 선택)와 견준 결과입니다. 감시 값은 이 이름을 낸다(`Editor.HoveredObject` 등). */
    ENUM()
    enum class AutomationObjectMatch : uint8
    {
        None = 0, ///< 견줄 오브젝트가 없다(아무것도 가리키지 않았다 · 선택이 없다)
        Same,     ///< 기준 오브젝트다
        Other,    ///< 다른 오브젝트다
    };

    /** @struct AutomationWatchRegistration @brief 등록 항목 하나입니다. 문자열과 함수는 등록한 이미지의 정적 저장소에 있습니다. 세 함수 중 하나만 있습니다. */
    struct AutomationWatchRegistration
    {
        /** @brief `SW_AUTOMATION_WATCH` 가 두는 정적 등록자입니다. 등록이 거절됐으면 내릴 때 빼지 않습니다(앞 등록을 지우지 않게). */
        using AutoRegister = NamedEntryAutoRegister<AutomationWatchRegistration>;

        const utf8*                  _pName{};          ///< `<기능>.<값>` (예: `Shooter.WeaponIndex`)
        const utf8*                  _pTooltip{};       ///< 무엇을 측정하는지 설명합니다.
        AutomationWatchFunction      _pFunction{};      ///< 씬 감시 값(인자 없음, 수)
        AutomationQueryWatchFunction _pQueryFunction{}; ///< 질의 감시 값(`target` · `key`, 수 또는 글)
        AutomationSceneWatchFunction _pSceneFunction{}; ///< 씬을 도는 감시 값(인자 없음, 수) — 레지스트리가 순회 열쇠를 넘긴다
        /// 벽시계 감시 값의 활동 수(`_bWallClock` 만). nullptr 은 진척을 낼 수 없는 바깥 일이다 — 그 대기는 시한만 본다(등록 자리에 까닭을 적는다)
        AutomationWatchActivityFunction _pActivityFunction{ nullptr };
        AutomationBoundWatchFunction    _pBoundFunction{ nullptr }; ///< 항목 자신을 받는 감시 값(실행 중에 지은 항목)
        const void*                     _pContext{ nullptr };       ///< `_pBoundFunction` 이 읽는 문맥(지은 쪽이 소유한다)
        /// 값이 무엇을 따라 바뀌는가 — 등록 매크로가 꼭 받는 인자라 기본값이 없다(`AutomationReadSource`)
        AutomationReadSource _source;
        bool                 _bNeedsTarget{}; ///< 단계에 `target` 이 꼭 있어야 합니다.
        bool                 _bNeedsKey{};    ///< 단계에 `key` 가 꼭 있어야 합니다.
        bool                 _bWallClock{};   ///< 값이 엔진 프레임이 아니라 바깥 일(자식 프로세스 · 컴파일러 · OS 파일 감시)을 따라 바뀝니다 — `WaitUntil` 은 `timeoutWall` 만 받는다.
        /// 측정값(시간 · 메모리)이라 실행마다 · 백엔드마다 다르다. `<Record>` 의 `measured` 칸이 참이고 백엔드 비교(`findRecordMismatches`)는 이름만 본다.
        bool _bMeasured{ false };
        /// 사진 앞 렌더 정착을 이루는 값이다(`SW_AUTOMATION_RENDER_STABLE_WALL_WATCH`, 예 `Assets.Pending`). 이 값을 기다리는 단계를 시작 검사가 정착 차례에 세고, 실행기는 그 대기에서 등장 디더를 끝내고(`AutomationRunner::finishAppearDither`) 게임 시간을 멈춘다(`holdGameTimeUntilAssetsReady`)
        bool _bRenderStableOrder{ false };

        static constexpr const utf8* kEntryType = "Automation watch";

        /** @brief 씬 감시 값 항목입니다(`SW_AUTOMATION_WATCH`). 등록 매크로마다 위치 인자 아홉 개를 적지 않게 종류마다 생성 함수를 둔다. */
        static constexpr AutomationWatchRegistration makeWatch( const utf8* pName, const utf8* pTooltip, AutomationWatchFunction pFunction, AutomationReadSource source )
        {
            AutomationWatchRegistration registration{ pName, pTooltip, pFunction, nullptr, nullptr, nullptr, nullptr, nullptr, source };
            return registration;
        }
        /** @brief 측정 감시 값 항목입니다(`SW_AUTOMATION_MEASURED_WATCH`). */
        static constexpr AutomationWatchRegistration makeMeasuredWatch( const utf8* pName, const utf8* pTooltip, AutomationWatchFunction pFunction, AutomationReadSource source )
        {
            AutomationWatchRegistration registration = makeWatch( pName, pTooltip, pFunction, source );
            registration._bMeasured                  = true;
            return registration;
        }
        /** @brief 바깥 일을 따르는 감시 값 항목입니다(`SW_AUTOMATION_WALL_WATCH`). */
        static constexpr AutomationWatchRegistration makeWallWatch( const utf8* pName, const utf8* pTooltip, AutomationWatchFunction pFunction, AutomationWatchActivityFunction pActivity,
                                                                    AutomationReadSource source )
        {
            AutomationWatchRegistration registration = makeWatch( pName, pTooltip, pFunction, source );
            registration._bWallClock                 = true;
            registration._pActivityFunction          = pActivity;
            return registration;
        }
        /** @brief 사진 앞 렌더 정착을 이루는 바깥 일 감시 값 항목입니다(`SW_AUTOMATION_RENDER_STABLE_WALL_WATCH`). */
        static constexpr AutomationWatchRegistration makeRenderStableWallWatch( const utf8* pName, const utf8* pTooltip, AutomationWatchFunction pFunction, AutomationWatchActivityFunction pActivity,
                                                                                AutomationReadSource source )
        {
            AutomationWatchRegistration registration = makeWallWatch( pName, pTooltip, pFunction, pActivity, source );
            registration._bRenderStableOrder         = true;
            return registration;
        }
        /** @brief 씬을 도는 감시 값 항목입니다(`SW_AUTOMATION_SCENE_WATCH`). */
        static constexpr AutomationWatchRegistration makeSceneWatch( const utf8* pName, const utf8* pTooltip, AutomationSceneWatchFunction pSceneFunction, AutomationReadSource source )
        {
            AutomationWatchRegistration registration = makeWatch( pName, pTooltip, nullptr, source );
            registration._pSceneFunction             = pSceneFunction;
            return registration;
        }
        /** @brief 질의 감시 값 항목입니다(`SW_AUTOMATION_QUERY_WATCH`). */
        static constexpr AutomationWatchRegistration makeQueryWatch( const utf8* pName, const utf8* pTooltip, AutomationQueryWatchFunction pQueryFunction, bool bNeedsTarget, bool bNeedsKey,
                                                                     AutomationReadSource source )
        {
            AutomationWatchRegistration registration = makeWatch( pName, pTooltip, nullptr, source );
            registration._pQueryFunction             = pQueryFunction;
            registration._bNeedsTarget               = bNeedsTarget;
            registration._bNeedsKey                  = bNeedsKey;
            return registration;
        }

        const utf8* getEntryName() const { return _pName; }
        /** @brief 값 함수 넷 가운데 꼭 하나만 있습니다. */
        bool isEntryValid() const { return ( _pFunction != nullptr ) + ( _pQueryFunction != nullptr ) + ( _pSceneFunction != nullptr ) + ( _pBoundFunction != nullptr ) == 1; }
        /** @brief 단계의 `target` · `key` 를 받는 감시 값입니다. 질의를 넘겨받는 함수는 질의 함수와 묶인 함수(`PROPERTY( Watch )` 컴포넌트 칸) 둘이다. */
        bool canTakeQuery() const { return _pQueryFunction != nullptr || _pBoundFunction != nullptr; }
        /**
         * @brief 등록 목록입니다(등록 순서 · 이름은 대소문자를 가린다). EngineDev 이미지의 함수 정적이라 게임 모듈이 바뀌어도 남는다.
         *        게임 스레드와 모듈 등록에서만 만진다.
         */
        SW_DEV_ENGINE_API static RegistrationList<const AutomationWatchRegistration>& getEntries();

        /** @brief @p source 의 값이 그린 프레임에서만 바뀌는가입니다 — 그 값의 대기는 그리며 기다리고, 읽는 단계 앞 프레임은 그린다. */
        [[nodiscard]] static constexpr bool needsDrawnFrame( AutomationReadSource source )
        {
            return source == AutomationReadSource::Render || source == AutomationReadSource::DrawnFrame;
        }
    };
} // namespace sw

/**
 * @brief 감시 값을 등록합니다(.cpp 의 파일 범위, `namespace sw` 안). @p id 는 정적 이름을 만드는 식별자, @p pName 은 시나리오가 쓰는 이름입니다.
 * @details 개발 전용 소스(DevFolders.json 의 `Dev/` · DevTools · GameFrameworkDev)에 둔다. 배포 구성은 EngineDev 를 짓지 않아 이 헤더를 include 하는 TU 가 컴파일되지 않는다.
 *          @p pName 은 글자 리터럴만 받는다(`"" pName` — 감시 매크로 넷이 같다). 바뀐 소스가 닿는 시나리오를 고르는 `Scripts/verify/affected_tests.py` 가 등록 줄의 글자를 읽는다.
 *          @p source 는 `Simulation` · `HostFrame` · `Render` · `DrawnFrame` 낱말이다(`AutomationReadSource` —감시 매크로 모두의 마지막 인자).
 */
#define SW_AUTOMATION_WATCH( id, pName, pTooltip, pFunction, source ) \
    SW_DEV_REGISTRATION_PATH_CHECK( "SW_AUTOMATION_WATCH" );          \
    SW_STATIC_REGISTRATION( AutomationWatchRegistration, id,          \
                            ::sw::AutomationWatchRegistration::makeWatch( "" pName, pTooltip, &::sw::AutomationWatchValue::readManagerWatch<pFunction>, ::sw::AutomationReadSource::source ) )

/**
 * @brief 측정 감시 값(시간 · 메모리 바이트처럼 실행마다 · 백엔드마다 다른 값)을 등록합니다. 인자는 `SW_AUTOMATION_WATCH` 와 같습니다.
 * @details `<Record>` 는 백엔드 사이에 같아야 하는 값의 계약이다. 이 값의 기록 줄은 비교에서 빠지고 보고 · 이력에만 남는다(언리얼 Gauntlet 도 성능 수치는 판정하지 않고 보고로 낸다).
 */
#define SW_AUTOMATION_MEASURED_WATCH( id, pName, pTooltip, pFunction, source ) \
    SW_DEV_REGISTRATION_PATH_CHECK( "SW_AUTOMATION_MEASURED_WATCH" );          \
    SW_STATIC_REGISTRATION( AutomationWatchRegistration, id,                   \
                            ::sw::AutomationWatchRegistration::makeMeasuredWatch( "" pName, pTooltip, &::sw::AutomationWatchValue::readManagerWatch<pFunction>, ::sw::AutomationReadSource::source ) )

/**
 * @brief 씬 전체를 도는 감시 값을 등록합니다. @p pSceneFunction 은 `bool( SceneIterationKey, const GameObjectManager*, float64& )` 입니다 — 레지스트리가 순회 열쇠를 넘긴다.
 * @details 찾을 컴포넌트가 등록 목록(`ComponentRegistry`)에 있으면 열쇠 없는 `SW_AUTOMATION_WATCH` 로 그 목록을 돈다. 이것은 등록 목록이 없는 타입을 고르는 틀(`AutomationComponentWatch`)의 자리다.
 */
#define SW_AUTOMATION_SCENE_WATCH( id, pName, pTooltip, pSceneFunction, source ) \
    SW_DEV_REGISTRATION_PATH_CHECK( "SW_AUTOMATION_SCENE_WATCH" );               \
    SW_STATIC_REGISTRATION( AutomationWatchRegistration, id,                     \
                            ::sw::AutomationWatchRegistration::makeSceneWatch( "" pName, pTooltip, &::sw::AutomationWatchValue::readSceneWatch<pSceneFunction>, ::sw::AutomationReadSource::source ) )

/**
 * @brief 바깥 일(자식 프로세스 · 컴파일러 · OS 파일 감시 · 워커 비동기 로드 · GPU 회수)을 따라 바뀌는 감시 값을 등록합니다. 인자는 `SW_AUTOMATION_WATCH` 와 같습니다.
 * @details 시나리오는 프레임을 실시간보다 빨리 돌리므로 프레임 · 시뮬레이션 초 시한은 바깥 일에 몇 초를 주는지 정하지 못한다(1400 프레임이 1 초였다 — 부하 걸린 기계에서 패키징이 졌다).
 *          그래서 이 값을 기다리는 `WaitUntil` 은 `timeoutWall` 만 받고, 다른 시한은 로드 오류다(언리얼 Gauntlet 의 외부 프로세스 대기도 벽시계 시한이다).
 *          @p pActivity(`AutomationWatchActivityFunction`)는 필수 인자다 — 활동 수가 정지 시한(`_stallWall`) 동안 그대로면 대기는 시한을 기다리지 않고 `WaitStalled` 로 진다
 *          (Gauntlet 하트비트 · 프로세스 층의 `kProcessStall` 와 같은 생각). 낼 진척이 없는 일(사건 하나 — OS 파일 감시 알림)만 nullptr 을 주고 그 자리에 까닭을 적는다.
 */
#define SW_AUTOMATION_WALL_WATCH( id, pName, pTooltip, pFunction, pActivity, source ) \
    SW_DEV_REGISTRATION_PATH_CHECK( "SW_AUTOMATION_WALL_WATCH" );                     \
    SW_STATIC_REGISTRATION( AutomationWatchRegistration, id,                          \
                            ::sw::AutomationWatchRegistration::makeWallWatch( "" pName, pTooltip, &::sw::AutomationWatchValue::readManagerWatch<pFunction>, pActivity, ::sw::AutomationReadSource::source ) )

/**
 * @brief 사진 앞 렌더 정착을 이루는 바깥 일 감시 값을 등록합니다(`Assets.Pending`). 인자는 `SW_AUTOMATION_WALL_WATCH` 와 같습니다.
 * @details 시나리오 시작 검사가 두 사진의 렌더 정착 차례를 견줄 때 이 값을 기다리는 대기 단계를 정착 단계로 센다(`AutomationWatchRegistration::_bRenderStableOrder`).
 */
#define SW_AUTOMATION_RENDER_STABLE_WALL_WATCH( id, pName, pTooltip, pFunction, pActivity, source ) \
    SW_DEV_REGISTRATION_PATH_CHECK( "SW_AUTOMATION_RENDER_STABLE_WALL_WATCH" );                     \
    SW_STATIC_REGISTRATION( AutomationWatchRegistration, id,                                        \
                            ::sw::AutomationWatchRegistration::makeRenderStableWallWatch( "" pName, pTooltip, &::sw::AutomationWatchValue::readManagerWatch<pFunction>, pActivity, ::sw::AutomationReadSource::source ) )

/**
 * @brief 질의 감시 값을 등록합니다(.cpp 의 파일 범위, `namespace sw` 안). 단계의 `target`(오브젝트 이름 · NPC id) · `key`(블랙보드 키 · 장소 id)를 받고 수나 글을 냅니다.
 * @details 시나리오: `<Expect watch="AI.State" target="AutoFarmer" is="Harvest"/>`, `<WaitUntil watch="Object.DistanceTo" target="Farmer" key="Bin" atMost="1"/>`.
 */
#define SW_AUTOMATION_QUERY_WATCH( id, pName, pTooltip, pQueryFunction, bNeedsTarget, bNeedsKey, source ) \
    SW_DEV_REGISTRATION_PATH_CHECK( "SW_AUTOMATION_QUERY_WATCH" );                                        \
    SW_STATIC_REGISTRATION( AutomationWatchRegistration, id,                                              \
                            ::sw::AutomationWatchRegistration::makeQueryWatch( "" pName, pTooltip, pQueryFunction, bNeedsTarget, bNeedsKey, ::sw::AutomationReadSource::source ) )
