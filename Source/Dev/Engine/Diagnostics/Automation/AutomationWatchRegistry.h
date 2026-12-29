/**
 * @file AutomationWatchRegistry.h
 * @brief 감시 값을 읽는 실행기 몫입니다. 질의(`AutomationWatchQuery`) · 대상 고르기(`AutomationTarget`) · 레지스트리 읽기(`AutomationWatchRegistry`)를 둔다.
 * @details 등록 항목 · 매크로는 `AutomationWatchRegistration.h`, 값 형식은 Engine 의 `Dev/Engine/Diagnostics/Automation/AutomationWatchValue.h` 에 있다.
 *          이 헤더는 실행기와 질의 감시 값을 적는 소스만 include 한다(등록만 하는 소스는 등록 헤더로 충분하다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionFwd.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class IAutomationStepContext;
    struct AutomationStep;

    /** @brief 질의의 `target` 을 오브젝트로 찾은 결과입니다. */
    ENUM()
    enum class AutomationTargetLookup : uint8
    {
        NotGiven = 0, ///< `target` 이 없다
        Found,        ///< 오브젝트 하나를 찾았다
        Missing,      ///< 그 이름(그 번호)의 오브젝트가 없다 — `Object.Exists` 는 0 이다
        Rejected,     ///< 글이 잘못됐거나 여럿 중 하나를 고를 수 없다 — 어떤 감시 값도 값을 내지 않는다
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
    class SW_DEV_ENGINE_API AutomationWatchQuery
    {
    public:
        const GameObjectManager*     _pManager{ nullptr };
        string_view                  _target{};
        string_view                  _key{};
        const IAutomationLogCounter* _pLogCounter{ nullptr }; ///< 실행기가 모은 로그 줄(`Log.Count`) — 실행기 밖(녹화기)에서는 없다

        /** @brief 활성 씬 @p pManager 에서 @p target 을 고르기 규칙으로 찾아 둔 질의를 만듭니다. @p target 이 비면 대상이 없는 질의입니다. */
        [[nodiscard]] static AutomationWatchQuery make( const GameObjectManager* pManager, string_view target, string_view key );
        /** @brief 이미 잡은 오브젝트 @p object 를 대상으로 하는 질의입니다. 이름으로 다시 찾지 않아 같은 이름이 여럿이어도 그 오브젝트다(디버그 HUD 의 대상). */
        [[nodiscard]] static AutomationWatchQuery makeForObject( const GameObjectManager& manager, const GameObject& object );

        const GameObject* findTargetObject() const { return _pTargetObject; }
        /** @brief 대상 오브젝트입니다. 없으면 @p outValue 에 까닭(`getTargetProblem`)을 적고 nullptr 입니다 — 대상에서 컴포넌트가 아닌 것을 읽는 감시 값이 씁니다. */
        [[nodiscard]] const GameObject* findTargetObject( AutomationWatchValue& outValue ) const;
        AutomationTargetLookup          getTargetLookup() const { return _targetLookup; }
        /** @brief 대상 오브젝트가 없을 때 그 까닭입니다(`no object named 'X'`, 여럿이라 고를 수 없음 등). 찾았으면 비어 있습니다. */
        const string& getTargetProblem() const { return _targetProblem; }
        /** @brief 대상에서 @p pWhat(예: `transform`)을 못 찾았을 때 실패 줄에 실을 까닭입니다 — 대상 오브젝트가 없으면 `getTargetProblem`, 있으면 `'X' has no transform` 입니다. */
        [[nodiscard]] string describeMissing( const utf8* pWhat ) const;
        /**
         * @brief 대상 오브젝트의 첫 @p TComponent(파생 포함)입니다. 대상이 없거나 그 컴포넌트가 없으면 @p outValue 에 까닭(`describeMissing( 형식 이름 )`)을 적고 nullptr 입니다.
         * @details 까닭의 형식 이름은 `TComponent::StaticType()` 에서 얻는다. 호출부가 이름을 손으로 적으면 철자가 자리마다 갈린다.
         *          정의는 `AutomationComponentWatch.h` 에 있다. 이 헤더는 에디터 창 View 가 읽어 씬 헤더(GameObject)를 끌어오지 않는다.
         */
        template <typename TComponent>
        [[nodiscard]] const TComponent* findTargetComponent( AutomationWatchValue& outValue ) const;

        /** @brief 활성 씬의 서브시스템 @p TSubsystem 입니다. 씬이 없으면 nullptr 입니다(`ISceneSubsystem::findSceneSubsystem`). */
        template <typename TSubsystem>
        [[nodiscard]] const TSubsystem* findSceneSubsystem() const
        {
            return TSubsystem::template findSceneSubsystem<TSubsystem>( _pManager );
        }

    private:
        AutomationWatchQuery() = default;

    private:
        const GameObject*      _pTargetObject{ nullptr };
        string                 _targetProblem{};
        AutomationTargetLookup _targetLookup{ AutomationTargetLookup::NotGiven };
    };

    /**
     * @struct AutomationTarget
     * @brief 시나리오의 `target` 글을 오브젝트 하나로 고르는 규칙입니다. 감시 값과 단계(`Mount` 의 rider 등)가 모두 이것을 씁니다.
     * @details 이름의 밑과 번호는 언리얼 `FName` 처럼 나눈다 — `Tree_3` 은 밑 `Tree`, 번호 3 이다(끝의 `_` + 0 으로 시작하지 않는 숫자). 같은 이름을 다시 만들면
     *          오브젝트 저장소가 `_2` · `_3` 을 붙이므로(`GameObjectRegistry::makeUniqueNameLocked`) 밑이 같은 오브젝트가 여럿 생긴다.
     *          - `Name` : 그 이름 그대로의 오브젝트. 밑이 `Name` 인 다른 살아 있는 오브젝트(`Name_2` …)가 있으면 고를 수 없다(`Rejected`) — 저장소가 번호를
     *            재사용하므로 "맨 앞의 것" 은 실행마다 다른 오브젝트일 수 있다. 조용히 첫째를 고르지 않는다.
     *          - `Name_3` : 그 이름 그대로(번호까지 적었으면 그 오브젝트를 뜻한 것이다).
     *          - `Name[N]` : 밑이 `Name` 인 살아 있는 오브젝트를 만든 순서(오브젝트 id 오름차순)로 늘어놓은 N 번째(0 부터). 없으면 `Missing`.
     */
    struct SW_DEV_ENGINE_API AutomationTarget
    {
        /**
         * @brief @p target 을 고릅니다. 찾으면 그 오브젝트(널 아님)입니다. 못 찾으면 그 까닭 — 종류 `NotFound` 는 없다(`Missing`),
         *        `InvalidArgument` 는 글이 틀렸거나 여럿 중 하나를 고를 수 없다(`Rejected`). 빈 @p target 은 `InvalidArgument` 다.
         */
        [[nodiscard]] static expected<GameObject*> find( GameObjectManager* pManager, string_view target );
        /** @brief 위와 같되 const 매니저(감시 질의)에서는 const 오브젝트입니다(`GameObjectManager::findGameObjectByName` 의 상수성). */
        [[nodiscard]] static expected<const GameObject*> find( const GameObjectManager* pManager, string_view target );
        /** @brief 활성 씬(`engine::ActiveSceneUtil::findActiveObjectManager`)에서 `find` 합니다. 사람이 적은 이름을 받는 개발 명령 · 감시 값이 쓴다. */
        [[nodiscard]] static expected<GameObject*> findInActiveScene( string_view target );

        /**
         * @brief @p target 으로 고른 오브젝트의 첫 @p TComponent(파생 포함)입니다. 못 고르면 `find` 의 까닭이고, 그 컴포넌트가 없으면 `NotFound`(대상 · 형식 이름)입니다.
         * @details 개발 명령 · 시나리오 단계 · 감시 값은 "찾기 → getComponent → 'X' has no T" 를 손으로 적지 않고 이것을 부른다.
         *          매니저의 상수성을 따른다(const 매니저면 `const T` 로 부른다). 정의는 `AutomationComponentWatch.h` 다(이 헤더는 GameObject 를 끌어오지 않는다).
         */
        template <typename TComponent, typename TManager>
        [[nodiscard]] static expected<TComponent*> findComponent( TManager* pManager, string_view target );
        /** @brief 활성 씬(`findInActiveScene`)에서 `findComponent` 합니다. */
        template <typename TComponent>
        [[nodiscard]] static expected<TComponent*> findComponentInActiveScene( string_view target );
        /** @brief `findComponentInActiveScene` 과 같되 그 컴포넌트가 시작했어야 합니다(`TComponent::isStarted`). 아직이면 `NotFound` 입니다. */
        template <typename TComponent>
        [[nodiscard]] static expected<TComponent*> findStartedComponentInActiveScene( string_view target );
        /** @brief 시나리오 단계 몫입니다. 문맥의 활성 씬에서 `findComponent` 하고, 못 찾으면 그 까닭을 단계 실패로 적고 nullptr 입니다. */
        template <typename TComponent>
        [[nodiscard]] static TComponent* findComponentForStep( IAutomationStepContext& context, const AutomationStep& step, string_view target );

    private:
        /** @brief `find` 두 상수성의 몸체입니다(.cpp). */
        template <typename TObject, typename TManager>
        static expected<TObject*> findIn( TManager* pManager, string_view target );
        /** @brief `findComponent*` 의 몸체입니다. 고른 결과 @p found 에서 컴포넌트를 꺼냅니다. */
        template <typename TComponent, typename TObject>
        static expected<TComponent*> findComponentOnObject( const expected<TObject*>& found, string_view target );
        /** @brief 컴포넌트를 못 꺼낸 까닭입니다. 대상(`'X' T`)에 @p target 과 형식 이름을 적는다. */
        [[nodiscard]] static unexpected<Error> failComponent( const utf8* pMessage, string_view target, const TypeInfo* pType );
    };

    /**
     * @class AutomationWatchRegistry
     * @brief 감시 값 레지스트리입니다. 모듈을 언로드하면(핫 리로드) 그 모듈의 감시 값도 빠집니다. 같은 이름이 둘이면 뒤의 것을 거절하고 오류를 남깁니다.
     * @details 목록은 Engine 이미지의 함수 정적(`AutomationWatchRegistration::getEntries`)이라 게임 모듈이 바뀌어도 남는다. 게임 스레드와 정적 초기화에서만 쓴다.
     */
    class AutomationWatchRegistry : public NamedEntryRegistry<AutomationWatchRegistration>
    {
    public:
        /** @brief 이름이 `<group>.` 으로 시작하는 씬 감시 값(대상이 필요 없고 바깥 일을 따르지 않는 것)을 등록 순서로 모읍니다. 디버그 HUD 범주가 보인다. */
        SW_DEV_ENGINE_API static void collectSceneWatches( string_view group, vector<const AutomationWatchRegistration*>& outListWatch );
        /** @brief @p object 의 컴포넌트가 적은 감시 값(`FUNCTION( Watch )` · `PROPERTY( Watch )`) 가운데 키가 필요 없고 바깥 일을 따르지 않는 것을 컴포넌트 차례로 모읍니다. `makeForObject` 질의로 읽는다. */
        SW_DEV_ENGINE_API static void collectObjectWatches( const GameObject& object, vector<const AutomationWatchRegistration*>& outListWatch );
        /** @brief 감시 값 하나를 읽습니다. 씬 감시 값은 `_pManager` 만 쓰고 수를 냅니다. 값이 없으면 false 입니다. */
        [[nodiscard]] SW_DEV_ENGINE_API static bool read( const AutomationWatchRegistration& registration, const AutomationWatchQuery& query, AutomationWatchValue& outValue );
        /** @brief 단계의 `watch` 칸이 가리키는 등록입니다. 칸이 없거나 그 이름의 등록이 없으면 nullptr 입니다. */
        [[nodiscard]] SW_DEV_ENGINE_API static const AutomationWatchRegistration* findRegistrationForStep( const AutomationStep& step );
    };
} // namespace sw
