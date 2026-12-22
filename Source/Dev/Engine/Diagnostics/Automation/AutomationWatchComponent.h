/**
 * @file AutomationWatchComponent.h
 * @brief 컴포넌트를 읽는 감시 값 도구입니다 — 씬의 첫 컴포넌트 감시 값(`AutomationComponentWatch` · 매크로)과 대상 오브젝트의 컴포넌트를 찾는 템플릿(`AutomationWatchQuery::findTargetComponent` · `AutomationTarget::findComponent*`)의 정의.
 * @details 게임마다 `findProbeDirector` 와 그것을 부르는 `read*` 함수 대여섯을 손으로 적었다(다섯 게임). 찾기 규칙(첫 것 · 없으면 값 없음)을 한 곳에 둔다.
 *          `AutomationWatchRegistry.h` 는 에디터 창(View)이 include 해도 되는 `Dev/Tools/Client/` 헤더(`AutomationLogCapture.h`)가 include 하므로 씬 헤더(GameObject)를 끌어오지 않는다(EditorLayers.toml panelViewGuard).
 *          컴포넌트를 찾는 감시 값 · 개발 명령 · 단계(.cpp)만 이 헤더를 include 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/IAutomationStepContext.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Foundation/Reflection/TypeInfo.h"

#include <type_traits>

namespace sw
{
    /** @brief 컴포넌트 감시 값의 몸통입니다. 매크로(`SW_AUTOMATION_COMPONENT_WATCH`)가 씁니다. */
    struct AutomationComponentWatch
    {
        /** @brief 씬의 첫 @p TComponent(파생 포함)입니다. 없거나 씬이 없으면 nullptr 입니다. 도는 것은 그 형식의 컴포넌트뿐입니다(타입별 버킷) — 열쇠는 감시 값 레지스트리가 넘긴다. */
        template <typename TComponent>
        static const TComponent* findFirst( const SceneIterationKey& key, const GameObjectManager* pManager )
        {
            const TComponent* pFound = nullptr;
            if ( pManager == nullptr )
                return nullptr;
            pManager->forEachComponentOfType<TComponent>( key, [&pFound]( const TComponent* pComponent )
            {
                if ( pFound == nullptr )
                    pFound = pComponent;
            } );
            return pFound;
        }

        /** @brief 첫 @p TComponent 에서 @p TRead(`bool( const TComponent&, float64& )`, 열거를 내면 `AutomationWatchValue&`)로 읽습니다. 컴포넌트가 없거나 @p TRead 가 false 면 값이 없습니다. */
        template <typename TComponent, auto TRead>
        [[nodiscard]] static bool read( const SceneIterationKey& key, const GameObjectManager* pManager, AutomationWatchValue& outValue )
        {
            const TComponent* pComponent = findFirst<TComponent>( key, pManager );
            return pComponent != nullptr && AutomationWatchValue::readWatch<TRead>( outValue, *pComponent );
        }

        /** @brief 첫 @p TComponent 의 인자 없는 const 게터(수 · bool · 열거 · `DevCounter`) @p TGetter 값입니다. 컴포넌트가 없으면 값이 없습니다. */
        template <typename TComponent, auto TGetter>
        [[nodiscard]] static bool readGetter( const SceneIterationKey& key, const GameObjectManager* pManager, AutomationWatchValue& outValue )
        {
            const TComponent* pComponent = findFirst<TComponent>( key, pManager );
            if ( pComponent == nullptr )
                return false;
            outValue.setValue( ( pComponent->*TGetter )() );
            return true;
        }
    };
} // namespace sw

namespace sw
{
    template <typename TComponent>
    const TComponent* AutomationWatchQuery::findTargetComponent( AutomationWatchValue& outValue ) const
    {
        const TComponent* pComponent = _pTargetObject != nullptr ? _pTargetObject->getComponent<TComponent>() : nullptr;
        if ( pComponent == nullptr )
            outValue.setText( describeMissing( TComponent::StaticType()->_name.c_str() ) );
        return pComponent;
    }

    template <typename TComponent, typename TObject>
    expected<TComponent*> AutomationTarget::findComponentOnObject( const expected<TObject*>& found, string_view target )
    {
        using TPlain = std::remove_const_t<TComponent>;
        if ( found.has_value() == false )
            return unexpected( found.error() );
        TComponent* const pComponent = ( *found )->template getComponent<TPlain>();
        if ( pComponent == nullptr )
            return failComponent( "the object has no component of that type", target, TPlain::StaticType() );
        return pComponent;
    }

    template <typename TComponent, typename TManager>
    expected<TComponent*> AutomationTarget::findComponent( TManager* pManager, string_view target )
    {
        return findComponentOnObject<TComponent>( find( pManager, target ), target );
    }

    template <typename TComponent>
    expected<TComponent*> AutomationTarget::findComponentInActiveScene( string_view target )
    {
        return findComponentOnObject<TComponent>( findInActiveScene( target ), target );
    }

    template <typename TComponent>
    expected<TComponent*> AutomationTarget::findStartedComponentInActiveScene( string_view target )
    {
        const expected<TComponent*> found = findComponentInActiveScene<TComponent>( target );
        if ( found.has_value() && ( *found )->isStarted() == false )
            return failComponent( "the component has not started yet", target, std::remove_const_t<TComponent>::StaticType() );
        return found;
    }

    template <typename TComponent>
    TComponent* AutomationTarget::findComponentForStep( IAutomationStepContext& context, const AutomationStep& step, string_view target )
    {
        const expected<TComponent*> found = findComponent<TComponent>( context.findActiveObjectManager(), target );
        if ( found.has_value() == false )
        {
            context.recordFailure( step, toString( found.error() ) );
            return nullptr;
        }
        return *found;
    }
} // namespace sw

/**
 * @brief 씬의 첫 @p TComponent 에서 값을 읽는 감시 값을 등록합니다(.cpp 의 파일 범위, `namespace sw` 안). @p pRead 는 `bool ( const TComponent&, float64& )` 이고, 열거를 내면 `bool ( const TComponent&, AutomationWatchValue& )` 로 `setEnum` 을 부릅니다.
 * @code
 *     static bool readNearestEnemyDistance( const ShooterPlayerComponent& player, float64& outValue ); // 적이 없으면 false(값 없음)
 *     SW_AUTOMATION_COMPONENT_WATCH( shooterNearestEnemyDistance, "Shooter.NearestEnemyDistance", "Distance to the nearest enemy chest; no value without enemies", ShooterPlayerComponent, &readNearestEnemyDistance, Simulation );
 * @endcode
 */
#define SW_AUTOMATION_COMPONENT_WATCH( id, pName, pTooltip, TComponent, pRead, source ) SW_AUTOMATION_SCENE_WATCH( id, pName, pTooltip, (&::sw::AutomationComponentWatch::read<TComponent, pRead>), source )

/**
 * @brief 씬의 첫 @p TComponent 의 const 게터 하나를 그대로 읽는 감시 값을 등록합니다. 열거 게터는 열거자 이름을 냅니다(시나리오는 `is="Name"`). 값을 가공하거나 "값 없음" 을 고르면 `SW_AUTOMATION_COMPONENT_WATCH` 를 씁니다.
 * @code
 *     SW_AUTOMATION_GETTER_WATCH( cityBuildCount, "City.BuildCount", "Roads and buildings placed this game", CityBuilderGameModeComponent, &CityBuilderGameModeComponent::getBuildCount, Simulation );
 * @endcode
 */
#define SW_AUTOMATION_GETTER_WATCH( id, pName, pTooltip, TComponent, pGetter, source ) SW_AUTOMATION_SCENE_WATCH( id, pName, pTooltip, (&::sw::AutomationComponentWatch::readGetter<TComponent, pGetter>), source )
