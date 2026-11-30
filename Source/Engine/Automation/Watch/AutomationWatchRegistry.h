/**
 * @file AutomationWatch.h
 * @brief 자동화 감시 값을 정의합니다. 시나리오의 `<Expect watch="…">` 가 읽는 이름 붙은 값이며, 게임과 키트가 .cpp 에 `SW_AUTOMATION_WATCH` 한 줄로 등록합니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/DevSourcePath.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "Engine/Foundation/SceneIterationKey.h"
#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Reflection/TypeFqn.h"

#include <type_traits>

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @struct AutomationWatchValue
     * @brief 감시 값이 내는 값 하나입니다. 수(`near` · `atLeast` 등으로 비교)나 글(`is` 로 비교 — AI 상태 · 일정 활동 이름)입니다.
     * @details 수 값도 `is` 로 비교할 수 있다(실행기가 끝의 0 을 정리한 글로 바꿔 비교한다). 글 값은 수 비교를 할 수 없다.
     *          열거는 `setEnum` 으로 열거자 이름(`ENUM()`)만 낸다. 번호를 내면 열거자가 끼거나 빠질 때 시나리오의 `equals="N"` 이 조용히 다른 값을 기다린다
     *          (언리얼 Automation 도 열거를 `UEnum::GetNameStringByValue` 글로 견준다). 그래서 열거를 `setNumber` 에 넘기는 호출은 컴파일되지 않는다.
     */
    struct AutomationWatchValue
    {
        string  _text{};
        float64 _number{ 0.0 };
        bool    _bText{ false };

        void setNumber( float64 number )
        {
            _number = number;
            _bText  = false;
        }
        template <typename E, std::enable_if_t<std::is_enum_v<E>, int> = 0>
        void setNumber( E ) = delete; // 열거는 setEnum — 번호는 열거자가 끼면 밀린다
        void setText( string_view text )
        {
            _text  = string( text );
            _bText = true;
        }
        /** @brief 열거자 @p value 의 이름(`ENUM()`)을 글로 냅니다. `ENUM()` 이 없거나 범위 밖이면 그 사실을 적은 글이라 `is` 비교가 진다. */
        template <typename E>
        void setEnum( E value )
        {
            static_assert( std::is_enum_v<E>, "setEnum takes an ENUM() enum" );
            setEnumValue( typeFqn<E>(), static_cast<int64>( value ) );
        }

        /**
         * @brief 등록 매크로가 감시 함수를 이 값을 쓰는 꼴로 맞춥니다. 수만 내는 함수는 `float64&` 로 적어도 된다(대부분의 감시 값).
         * @details 열거를 내는 함수는 `AutomationWatchValue&` 를 받아 `setEnum` 을 부른다. 등록 항목의 함수 꼴은 하나라 레지스트리 · 실행기가 수 · 글을 가르지 않는다.
         */
        template <auto TFunction>
        [[nodiscard]] static bool readManagerWatch( const GameObjectManager* pManager, AutomationWatchValue& outValue )
        {
            if constexpr ( std::is_invocable_v<decltype( TFunction ), const GameObjectManager*, AutomationWatchValue&> )
            {
                return TFunction( pManager, outValue );
            }
            else
            {
                float64 number = 0.0;
                if ( TFunction( pManager, number ) == false )
                    return false;
                outValue.setNumber( number );
                return true;
            }
        }

        template <auto TFunction>
        [[nodiscard]] static bool readSceneWatch( const SceneIterationKey& key, const GameObjectManager* pManager, AutomationWatchValue& outValue )
        {
            if constexpr ( std::is_invocable_v<decltype( TFunction ), SceneIterationKey, const GameObjectManager*, AutomationWatchValue&> )
            {
                return TFunction( key, pManager, outValue );
            }
            else
            {
                float64 number = 0.0;
                if ( TFunction( key, pManager, number ) == false )
                    return false;
                outValue.setNumber( number );
                return true;
            }
        }

    private:
        SW_API void setEnumValue( const hashed_string& enumTypeFqn, int64 value );
    };

    /** @brief 감시 값 함수입니다. 활성 씬의 오브젝트 매니저(없으면 nullptr)를 받아 값을 씁니다. 값을 낼 수 없으면(대상 없음) false 입니다. 게임 스레드에서 부릅니다. */
    using AutomationWatchFunction = bool ( * )( const GameObjectManager* pManager, AutomationWatchValue& outValue );
    /** @brief 씬을 도는 감시 값 함수입니다(`SW_AUTOMATION_SCENE_WATCH`). 레지스트리가 순회 열쇠를 넘긴다 — 틱 코드는 열쇠가 없다(`SceneIterationKey`). */
    using AutomationSceneWatchFunction = bool ( * )( const SceneIterationKey& key, const GameObjectManager* pManager, AutomationWatchValue& outValue );
    /**
     * @brief 벽시계 감시 값의 활동 수 함수입니다(`SW_AUTOMATION_WALL_WATCH`). 따르는 바깥 일이 나아가면 바뀌는 수(읽은 바이트 · 남은 일 수 · 받은 출력 줄 수)를 냅니다.
     * @details `<WaitUntil timeoutWallSeconds>` 는 이 수가 `Config/Dev/DevConfig.json:_scenarioRun` 의 `_stallWallSeconds` 동안 그대로면 `WaitStalled` 로 진다. 게임 스레드에서 프레임마다 부른다 — 비싼 훑기를 하지 않는다.
     */
    using AutomationWatchActivityFunction = uint64 ( * )( const GameObjectManager* pManager );
} // namespace sw

namespace sw
{
    /** @brief 감시 값이 오브젝트 하나를 기준 오브젝트(시나리오가 고른 오브젝트 · 선택)와 견준 결과입니다. 감시 값은 이 이름을 낸다(`Editor.HoveredObject` 등). */
    ENUM()
    enum class AutomationObjectMatch : uint8
    {
        None = 0, ///< 견줄 오브젝트가 없다(아무것도 가리키지 않았다 · 선택이 없다)
        Same,     ///< 기준 오브젝트다
        Other     ///< 다른 오브젝트다
    };

    /** @brief 질의의 `target` 을 오브젝트로 찾은 결과입니다. */
    enum class AutomationTargetLookup : uint8
    {
        NotGiven = 0, ///< `target` 이 없다
        Found,        ///< 오브젝트 하나를 찾았다
        Missing,      ///< 그 이름(그 번호)의 오브젝트가 없다 — `Object.Exists` 는 0 이다
        Rejected      ///< 글이 잘못됐거나 여럿 중 하나를 고를 수 없다 — 어떤 감시 값도 값을 내지 않는다
    };

    /**
     * @class IAutomationLogCounter
     * @brief 시나리오 실행기가 모은 로그 줄을 세는 창구입니다. 실행기가 감시 값 문맥(`AutomationWatchQuery::_pLogCounter`)으로 넘긴다 — 감시 값이 전역 수집기를 찾지 않는다.
     */
    class IAutomationLogCounter
    {
    public:
        virtual ~IAutomationLogCounter() = default;
        /** @brief 실행이 시작된 뒤 모은 줄 가운데 종류 id 가 @p id 인 줄 수입니다(`<ExpectLog id>` 가 세는 줄과 같다). */
        [[nodiscard]] virtual uint32 countLogLinesWithID( string_view id ) const = 0;
    };

    /**
     * @class AutomationWatchQuery
     * @brief 질의 감시 값이 받는 인자입니다. 단계의 `target` · `key` 속성이 들어옵니다. 만드는 길은 `make` 하나라 대상 고르기 규칙(`AutomationTarget`)을 건너뛸 수 없습니다.
     * @details 오브젝트가 아닌 대상(일정 NPC id)은 `_target` 글로 찾고, 오브젝트 대상은 `findTargetObject` 로 받는다. 못 찾았으면 `getTargetProblem` 이 실패 줄에 실을 까닭이다.
     */
    class SW_API AutomationWatchQuery
    {
    public:
        const GameObjectManager*     _pManager{ nullptr };
        string_view                  _target{};
        string_view                  _key{};
        const IAutomationLogCounter* _pLogCounter{ nullptr }; ///< 실행기가 모은 로그 줄(`Log.Count`) — 실행기 밖(녹화기)에서는 없다

        /** @brief 활성 씬 @p pManager 에서 @p target 을 고르기 규칙으로 찾아 둔 질의를 만듭니다. @p target 이 비면 대상이 없는 질의입니다. */
        [[nodiscard]] static AutomationWatchQuery make( const GameObjectManager* pManager, string_view target, string_view key );

        const GameObject* findTargetObject() const { return _pTargetObject; }
        /** @brief 대상 오브젝트입니다. 없으면 @p outValue 에 까닭(`getTargetProblem`)을 적고 nullptr 입니다 — 대상에서 컴포넌트가 아닌 것을 읽는 감시 값이 씁니다. */
        [[nodiscard]] const GameObject* findTargetObject( AutomationWatchValue& outValue ) const
        {
            if ( _pTargetObject == nullptr )
                outValue.setText( _targetProblem );
            return _pTargetObject;
        }
        AutomationTargetLookup getTargetLookup() const { return _targetLookup; }
        /** @brief 대상 오브젝트가 없을 때 그 까닭입니다(`no object named 'X'`, 여럿이라 고를 수 없음 등). 찾았으면 비어 있습니다. */
        const string& getTargetProblem() const { return _targetProblem; }
        /** @brief 대상에서 @p pWhat(예: `transform`)을 못 찾았을 때 실패 줄에 실을 까닭입니다 — 대상 오브젝트가 없으면 `getTargetProblem`, 있으면 `'X' has no transform` 입니다. */
        [[nodiscard]] string describeMissing( const utf8* pWhat ) const;
        /**
         * @brief 대상 오브젝트의 첫 @p TComponent(파생 포함)입니다. 대상이 없거나 그 컴포넌트가 없으면 @p outValue 에 까닭(`describeMissing( pWhat )`)을 적고 nullptr 입니다.
         * @details 감시 값마다 "대상 찾기 → 컴포넌트 찾기 → 없으면 까닭 적기" 를 따로 적어 까닭 글이 자리마다 갈렸다(대상 글 대신 오브젝트 이름을 적은 곳). 한 곳에 둔다.
         *          정의는 `AutomationWatchComponent.h` 에 있다 — 이 헤더는 GameObject 를 끌어오지 않는다(에디터 창 View 가 읽는 헤더라 씬 헤더가 금지다).
         */
        template <typename TComponent>
        [[nodiscard]] const TComponent* findTargetComponent( const utf8* pWhat, AutomationWatchValue& outValue ) const;

    private:
        AutomationWatchQuery() = default;

    private:
        const GameObject*      _pTargetObject{ nullptr };
        string                 _targetProblem{};
        AutomationTargetLookup _targetLookup{ AutomationTargetLookup::NotGiven };
    };
} // namespace sw

namespace sw
{
    /**
     * @struct AutomationTarget
     * @brief 시나리오의 `target` 글을 오브젝트 하나로 고르는 규칙입니다. 감시 값과 단계(`Mount` 의 rider 등)가 모두 이것을 씁니다.
     * @details 이름의 밑과 번호는 언리얼 `FName` 처럼 나눈다 — `Tree_3` 은 밑 `Tree`, 번호 3 이다(끝의 `_` + 0 으로 시작하지 않는 숫자). 같은 이름을 다시 만들면
     *          오브젝트 저장소가 `_2` · `_3` 을 붙이므로(`GameObjectStore::makeUniqueNameUnlocked`) 밑이 같은 오브젝트가 여럿 생긴다.
     *          - `Name` : 그 이름 그대로의 오브젝트. 밑이 `Name` 인 다른 살아 있는 오브젝트(`Name_2` …)가 있으면 고를 수 없다(`Rejected`) — 저장소가 번호를
     *            재사용하므로 "맨 앞의 것" 은 실행마다 다른 오브젝트일 수 있다. 조용히 첫째를 고르지 않는다.
     *          - `Name_3` : 그 이름 그대로(번호까지 적었으면 그 오브젝트를 뜻한 것이다).
     *          - `Name[N]` : 밑이 `Name` 인 살아 있는 오브젝트를 만든 순서(오브젝트 id 오름차순)로 늘어놓은 N 번째(0 부터). 없으면 `Missing`.
     */
    struct SW_API AutomationTarget
    {
        /**
         * @brief @p target 을 고릅니다. 찾으면 그 오브젝트(널 아님)입니다. 못 찾으면 그 까닭 — 종류 `NotFound` 는 없다(`Missing`),
         *        `InvalidArgument` 는 글이 틀렸거나 여럿 중 하나를 고를 수 없다(`Rejected`). 빈 @p target 은 `InvalidArgument` 다.
         */
        [[nodiscard]] static expected<GameObject*> find( GameObjectManager* pManager, string_view target );
        /** @brief 위와 같되 const 매니저(감시 질의)에서는 const 오브젝트입니다(`GameObjectManager::findGameObjectByName` 의 상수성). */
        [[nodiscard]] static expected<const GameObject*> find( const GameObjectManager* pManager, string_view target );
        /** @brief `find` 의 까닭을 질의의 결과 종류로 옮깁니다. */
        [[nodiscard]] static AutomationTargetLookup classifyLookupError( const Error& error );
        /** @brief `find` 의 까닭을 실패 줄 글(`문장: 대상`)로 짓습니다. */
        [[nodiscard]] static string describe( const Error& error );

    private:
        /** @brief `find` 두 상수성의 몸체입니다(.cpp). */
        template <typename TObject, typename TManager>
        static expected<TObject*> findIn( TManager* pManager, string_view target );
    };
} // namespace sw

namespace sw
{
    /** @brief 질의 감시 값 함수입니다. 값을 낼 수 없으면 false 이며 @p outValue 의 글에 이유를 적을 수 있습니다(실패 보고에 실린다). 게임 스레드에서 부릅니다. */
    using AutomationQueryWatchFunction = bool ( * )( const AutomationWatchQuery& query, AutomationWatchValue& outValue );

    /**
     * @brief 감시 값이 무엇을 따라 바뀌는가입니다. 등록 매크로의 마지막 인자(`Simulation` · `Render`)로 꼭 적는다. 빠뜨리면 매크로 인자 수가 맞지 않아 컴파일되지 않는다.
     * @details `<WaitUntil>` 은 `Simulation` 값을 그리지 않는 프레임(`SimulationOnlyFrameCounterSubsystem`, `<AdvanceSimulation>` 과 같은 길)으로 기다리고, `Render` 값만 그리며 기다린다.
     *          그리지 않는 프레임에도 게임 스레드 프레임(입력 · 씬 틱 · UI 레이아웃 · 패킷 짓기의 LOD · 그려진 화면비)은 그대로 돈다. 렌더 스레드가 패스를 기록하거나 GPU 가 돌아야
     *          바뀌는 값(GPU 판독 · 시간 · 정착 · 그린 프레임 수 · 컬링 통계 · 글리프 배치 · 미리보기 장면 · 굽기)은 `Render` 다.
     *          언리얼 Automation 의 latent command 는 모두 그리는 틱에서 돌고 Gauntlet · 기능 테스트는 `-nullrhi` 로 통째로 그리지 않는다. 여기서는 값마다 고른다.
     */
    enum class AutomationWatchSource : uint8
    {
        Simulation, ///< 게임 상태 · 컴포넌트 값 · 이벤트 · 바깥 일(파일 · 프로세스)
        Render,     ///< 렌더 스레드 · GPU 가 낸 값
    };

    /** @struct AutomationWatchRegistration @brief 등록 항목 하나입니다. 문자열과 함수는 등록한 이미지의 정적 저장소에 있습니다. 세 함수 중 하나만 있습니다. */
    struct AutomationWatchRegistration
    {
        const utf8*                  _pName{};          ///< `<기능>.<값>` (예: `Shooter.WeaponIndex`)
        const utf8*                  _pTooltip{};       ///< 무엇을 측정하는지 설명합니다.
        AutomationWatchFunction      _pFunction{};      ///< 씬 감시 값(인자 없음, 수)
        AutomationQueryWatchFunction _pQueryFunction{}; ///< 질의 감시 값(`target` · `key`, 수 또는 글)
        bool                         _bNeedsTarget{};   ///< 단계에 `target` 이 꼭 있어야 합니다.
        bool                         _bNeedsKey{};      ///< 단계에 `key` 가 꼭 있어야 합니다.
        bool                         _bWallClock{};     ///< 값이 엔진 프레임이 아니라 바깥 일(자식 프로세스 · 컴파일러 · OS 파일 감시)을 따라 바뀝니다 — `WaitUntil` 은 `timeoutWallSeconds` 만 받는다.
        AutomationSceneWatchFunction _pSceneFunction{}; ///< 씬을 도는 감시 값(인자 없음, 수) — 레지스트리가 순회 열쇠를 넘긴다
        /// 벽시계 감시 값의 활동 수(`_bWallClock` 만). nullptr 은 진척을 낼 수 없는 바깥 일이다 — 그 대기는 시한만 본다(등록 자리에 까닭을 적는다)
        AutomationWatchActivityFunction _pActivityFunction{ nullptr };
        /// 측정값(시간 · 메모리)이라 실행마다 · 백엔드마다 다르다. `<Record>` 줄에 `kMeasuredRecordTag` 가 붙고 백엔드 비교(`findRecordMismatches`)에서 빠진다.
        bool _bMeasured{ false };
        /// 값이 무엇을 따라 바뀌는가 — 등록 매크로가 꼭 받는 인자라 기본값이 없다(`AutomationWatchSource`)
        AutomationWatchSource _source;

        static constexpr const utf8* kEntryKind = "Automation watch";
        /** @brief 측정 감시 값의 기록 줄에서 이름 뒤, ` = ` 앞에 붙는 표지입니다(`frame 300 Save.CaptureMs [measured] = 1.2`). */
        static constexpr const utf8* kMeasuredRecordTag = " [measured]";

        const utf8* getEntryName() const { return _pName; }
        /** @brief 값 함수 셋 가운데 꼭 하나만 있습니다. */
        bool isEntryValid() const { return ( _pFunction != nullptr ) + ( _pQueryFunction != nullptr ) + ( _pSceneFunction != nullptr ) == 1; }
        /**
         * @brief 등록 목록입니다(등록 순서 · 이름은 대소문자를 가린다). Engine 이미지의 함수 정적이라 게임 모듈이 바뀌어도 남는다.
         *        핫 리로드가 올리는 교체 이미지의 같은 이름은 대체한다(`RegistrationReloadScope`). 게임 스레드와 정적 초기화에서만 만진다.
         */
        SW_API static RegistrationList<const AutomationWatchRegistration>& getEntries();
    };
} // namespace sw

namespace sw
{
    /**
     * @class AutomationWatchRegistry
     * @brief 감시 값 레지스트리입니다. 모듈을 언로드하면(핫 리로드) 그 모듈의 감시 값도 빠집니다. 같은 이름이 둘이면 뒤의 것을 거절하고 오류를 남깁니다.
     * @details 레지스트리는 Engine 이미지의 함수 정적이라 게임 모듈이 바뀌어도 남는다(`GameAutoplay` 와 같은 구조). 게임 스레드와 정적 초기화에서만 쓴다.
     */
    class AutomationWatchRegistry : public NamedEntryRegistry<AutomationWatchRegistration>
    {
    public:
        /** @brief 이름이 `<group>.` 으로 시작하는 씬 감시 값(대상이 필요 없고 바깥 일을 따르지 않는 것)을 등록 순서로 모읍니다. 디버그 HUD 범주가 보인다. */
        SW_API static void collectSceneWatches( string_view group, vector<const AutomationWatchRegistration*>& outListWatch );
        /** @brief 감시 값 하나를 읽습니다. 씬 감시 값은 `_pManager` 만 쓰고 수를 냅니다. 값이 없으면 false 입니다. */
        [[nodiscard]] SW_API static bool read( const AutomationWatchRegistration& registration, const AutomationWatchQuery& query, AutomationWatchValue& outValue );
    };

    /** @brief `SW_AUTOMATION_WATCH` 가 두는 정적 등록자입니다. 등록이 거절됐으면 내릴 때 빼지 않습니다(앞 등록을 지우지 않게). */
    SW_DEFINE_NAMED_ENTRY_REGISTRAR( AutomationWatchRegistrar, AutomationWatchRegistration );
} // namespace sw

#if !defined( SW_SHIPPING )

    /**
     * @brief 감시 값을 등록합니다(.cpp 의 파일 범위, `namespace sw` 안). @p id 는 정적 이름을 만드는 식별자, @p pName 은 시나리오가 쓰는 이름입니다.
     * @details 개발 전용 소스(DevFolders.json 의 `Dev/` · DevTools · GameFrameworkDev)에 둔다. 배포 구성에서 이 매크로는 컴파일 오류다(배포가 짓는 TU 에 감시 값 본문을 둘 수 없다).
     *          @p pName 은 글자 리터럴만 받는다(`"" pName` — 감시 매크로 넷이 같다). 바뀐 소스가 닿는 시나리오를 고르는 `Scripts/verify/affected_scenarios.py` 가 등록 줄의 글자를 읽는다.
     *          @p source 는 `Simulation` 이나 `Render` 낱말이다(`AutomationWatchSource` — 감시 매크로 모두의 마지막 인자).
     */
    #define SW_AUTOMATION_WATCH( id, pName, pTooltip, pFunction, source ) \
        SW_DEV_REGISTRATION_PATH_CHECK( "SW_AUTOMATION_WATCH" );          \
        SW_STATIC_REGISTRATION( automationWatch, ::sw::AutomationWatchRegistration, ::sw::AutomationWatchRegistrar, id, "" pName, pTooltip, (&::sw::AutomationWatchValue::readManagerWatch<pFunction>), nullptr, false, false, false, nullptr, nullptr, false, ::sw::AutomationWatchSource::source )

    /**
     * @brief 측정 감시 값(시간 · 메모리 바이트처럼 실행마다 · 백엔드마다 다른 값)을 등록합니다. 인자는 `SW_AUTOMATION_WATCH` 와 같습니다.
     * @details `<Record>` 는 백엔드 사이에 같아야 하는 값의 계약이다. 이 값의 기록 줄은 비교에서 빠지고 보고 · 이력에만 남는다(언리얼 Gauntlet 도 성능 수치는 판정하지 않고 보고로 낸다).
     */
    #define SW_AUTOMATION_MEASURED_WATCH( id, pName, pTooltip, pFunction, source ) \
        SW_DEV_REGISTRATION_PATH_CHECK( "SW_AUTOMATION_MEASURED_WATCH" );          \
        SW_STATIC_REGISTRATION( automationWatch, ::sw::AutomationWatchRegistration, ::sw::AutomationWatchRegistrar, id, "" pName, pTooltip, (&::sw::AutomationWatchValue::readManagerWatch<pFunction>), nullptr, false, false, false, nullptr, nullptr, true, ::sw::AutomationWatchSource::source )

    /**
     * @brief 씬 전체를 도는 감시 값을 등록합니다. @p pSceneFunction 은 `bool( SceneIterationKey, const GameObjectManager*, float64& )` 입니다 — 레지스트리가 순회 열쇠를 넘긴다.
     * @details 찾을 컴포넌트가 등록 목록(`ComponentRegistry`)에 있으면 열쇠 없는 `SW_AUTOMATION_WATCH` 로 그 목록을 돈다. 이것은 등록 목록이 없는 타입을 고르는 틀(`AutomationComponentWatch`)의 자리다.
     */
    #define SW_AUTOMATION_SCENE_WATCH( id, pName, pTooltip, pSceneFunction, source ) \
        SW_DEV_REGISTRATION_PATH_CHECK( "SW_AUTOMATION_SCENE_WATCH" );               \
        SW_STATIC_REGISTRATION( automationWatch, ::sw::AutomationWatchRegistration, ::sw::AutomationWatchRegistrar, id, "" pName, pTooltip, nullptr, nullptr, false, false, false, (&::sw::AutomationWatchValue::readSceneWatch<pSceneFunction>), nullptr, false, ::sw::AutomationWatchSource::source )

    /**
     * @brief 바깥 일(자식 프로세스 · 컴파일러 · OS 파일 감시 · 워커 비동기 로드 · GPU 회수)을 따라 바뀌는 감시 값을 등록합니다. 인자는 `SW_AUTOMATION_WATCH` 와 같습니다.
     * @details 시나리오는 프레임을 실시간보다 빨리 돌리므로 프레임 · 시뮬레이션 초 시한은 바깥 일에 몇 초를 주는지 정하지 못한다(1400 프레임이 1 초였다 — 부하 걸린 기계에서 패키징이 졌다).
     *          그래서 이 값을 기다리는 `WaitUntil` 은 `timeoutWallSeconds` 만 받고, 다른 시한은 로드 오류다(언리얼 Gauntlet 의 외부 프로세스 대기도 벽시계 시한이다).
     *          @p pActivity(`AutomationWatchActivityFunction`)는 필수 인자다 — 활동 수가 정지 시한(`_stallWallSeconds`) 동안 그대로면 대기는 시한을 기다리지 않고 `WaitStalled` 로 진다
     *          (Gauntlet 하트비트 · 프로세스 층의 `kProcessStallSeconds` 와 같은 생각). 낼 진척이 없는 일(사건 하나 — OS 파일 감시 알림)만 nullptr 을 주고 그 자리에 까닭을 적는다.
     */
    #define SW_AUTOMATION_WALL_WATCH( id, pName, pTooltip, pFunction, pActivity, source ) \
        SW_DEV_REGISTRATION_PATH_CHECK( "SW_AUTOMATION_WALL_WATCH" );                     \
        SW_STATIC_REGISTRATION( automationWatch, ::sw::AutomationWatchRegistration, ::sw::AutomationWatchRegistrar, id, "" pName, pTooltip, (&::sw::AutomationWatchValue::readManagerWatch<pFunction>), nullptr, false, false, true, nullptr, pActivity, false, ::sw::AutomationWatchSource::source )

    /**
     * @brief 질의 감시 값을 등록합니다(.cpp 의 파일 범위, `namespace sw` 안). 단계의 `target`(오브젝트 이름 · NPC id) · `key`(블랙보드 키 · 장소 id)를 받고 수나 글을 냅니다.
     * @details 시나리오: `<Expect watch="AI.State" target="AutoFarmer" is="Harvest"/>`, `<WaitUntil watch="Object.DistanceTo" target="Farmer" key="Bin" atMost="1"/>`.
     */
    #define SW_AUTOMATION_QUERY_WATCH( id, pName, pTooltip, pQueryFunction, bNeedsTarget, bNeedsKey, source ) \
        SW_DEV_REGISTRATION_PATH_CHECK( "SW_AUTOMATION_QUERY_WATCH" );                                        \
        SW_STATIC_REGISTRATION( automationWatch, ::sw::AutomationWatchRegistration, ::sw::AutomationWatchRegistrar, id, "" pName, pTooltip, nullptr, pQueryFunction, bNeedsTarget, bNeedsKey, false, nullptr, nullptr, false, ::sw::AutomationWatchSource::source )

#else

// 자동화를 뺀 배포본(`SW_SHIPPING`): 감시 값은 개발 전용 소스에만 둔다 — 배포가 짓는 TU 에 두면 컴파일되지 않는다.
    #define SW_AUTOMATION_WATCH( id, pName, pTooltip, pFunction, source )                                     static_assert( false, "SW_AUTOMATION_WATCH is a development registration: move it to a development-only source (a Dev/ folder of DevFolders.json, Tests/, DevTools or GameFrameworkDev) - shipping does not build those" )
    #define SW_AUTOMATION_MEASURED_WATCH( id, pName, pTooltip, pFunction, source )                            static_assert( false, "SW_AUTOMATION_MEASURED_WATCH is a development registration: move it to a development-only source (a Dev/ folder of DevFolders.json, Tests/, DevTools or GameFrameworkDev) - shipping does not build those" )
    #define SW_AUTOMATION_WALL_WATCH( id, pName, pTooltip, pFunction, pActivity, source )                     static_assert( false, "SW_AUTOMATION_WALL_WATCH is a development registration: move it to a development-only source (a Dev/ folder of DevFolders.json, Tests/, DevTools or GameFrameworkDev) - shipping does not build those" )
    #define SW_AUTOMATION_SCENE_WATCH( id, pName, pTooltip, pSceneFunction, source )                          static_assert( false, "SW_AUTOMATION_SCENE_WATCH is a development registration: move it to a development-only source (a Dev/ folder of DevFolders.json, Tests/, DevTools or GameFrameworkDev) - shipping does not build those" )
    #define SW_AUTOMATION_QUERY_WATCH( id, pName, pTooltip, pQueryFunction, bNeedsTarget, bNeedsKey, source ) static_assert( false, "SW_AUTOMATION_QUERY_WATCH is a development registration: move it to a development-only source (a Dev/ folder of DevFolders.json, Tests/, DevTools or GameFrameworkDev) - shipping does not build those" )

#endif // !SW_SHIPPING
