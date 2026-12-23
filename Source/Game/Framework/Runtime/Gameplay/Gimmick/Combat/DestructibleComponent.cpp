#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Destruction/Fracture/FractureBaseComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class DestructibleComponent
     * @brief 부서지는 엄폐물입니다. 받은 피해가 `_listStageThreshold` 를 넘을 때마다 단계가 오르고("Stage" 연출과 회로 신호), 마지막 임계값을 넘으면 몸을 끕니다.
     * @details 같은 오브젝트의 트리거 신호에 단계(0..)를 넣어 회로가 읽게 한다. 오브젝트에 파괴 컴포넌트(`FractureBaseComponent`)가 있으면 단계가 오를 때마다
     *          중심에 변형(`_stageStrain` × 단계 비율)을 주어 조각을 깎아 내고, 마지막 단계에서는 몸을 끄는 대신 `_shatterStrain` 으로 통째로 부순다.
     *          파쇄 데이터가 없으면 몸을 끈다(`GimmickCueEvent` "Destroyed").
     */
    REFLECT( Category = "Gimmick", DisplayName = "Destructible", Tooltip = "Damage stages ending in destruction (fracture hook)" )
    class DestructibleComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr Duration kTickInterval = kFixedStepTickInterval;

        explicit DestructibleComponent( GameObject& owner );
        ~DestructibleComponent() override = default;

        void onTick( TickContext& context ) override;
        /** @brief 몸의 켜짐은 상태에 싣지 않는다 — 되돌린 단계에서 다시 세운다. */
        void onStateApplied( bool bRestored ) override;
        void stepOnce();

        int32 getStage() const { return _stage; }
        bool  isDestroyed() const { return _stage >= static_cast<int32>( _listStageThreshold.size() ) && _listStageThreshold.empty() == false; }

    private:
        PROPERTY( Category = "Destructible", DisplayName = "Stage Thresholds", Tooltip = "Total damage at which each stage begins; the last destroys" )
        vector<float32> _listStageThreshold{ 20.0f, 50.0f };
        PROPERTY( Category = "Destructible", DisplayName = "Stage Strain", Min = 0.0, Tooltip = "Fracture strain at the centre when a stage is reached (scaled by stage / last)" )
        float32 _stageStrain{ 80.0f };
        PROPERTY( Category = "Destructible", DisplayName = "Shatter Strain", Min = 0.0, Tooltip = "Fracture strain that shatters the object at the last stage" )
        float32 _shatterStrain{ 600.0f };
        PROPERTY( RuntimeState, Category = "Destructible", DisplayName = "Damage Taken", Tooltip = "Runtime" )
        float32 _damageTaken{ 0.0f };
        PROPERTY( RuntimeState, Min = 0, Category = "Destructible", DisplayName = "Stage", Tooltip = "Runtime" )
        int32 _stage{ 0 }; ///< 임계값 목록의 자리다. 음수를 읽으면 `stepOnce` 가 목록 밖을 읽으므로 읽기가 거절한다
    };

    DestructibleComponent::DestructibleComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void DestructibleComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &DestructibleComponent::stepOnce );
    }

    void DestructibleComponent::onStateApplied( bool /*bRestored*/ )
    {
        GameObject&                  owner     = getOwner();
        const FractureBaseComponent* pFracture = owner.getComponent<FractureBaseComponent>();
        if ( pFracture == nullptr || pFracture->hasFractureData() == false ) // 파쇄 몸은 조각 상태가 따로 있다
            GimmickUtil::setBodyActive( owner, isDestroyed() == false, this );
    }

    void DestructibleComponent::stepOnce()
    {
        GameObject&              owner    = getOwner();
        GimmickTriggerComponent* pTrigger = getOwner().getComponent<GimmickTriggerComponent>();
        if ( pTrigger == nullptr )
            return;
        if ( isDestroyed() )
        {
            pTrigger->setSignal( static_cast<float32>( _stage ) ); // 되살린 판의 트리거는 신호를 싣지 않는다 — 부서진 단계에서 다시 낸다
            return;
        }
        _damageTaken += pTrigger->consumeDamage();
        const int32            stageCount = static_cast<int32>( _listStageThreshold.size() );
        FractureBaseComponent* pFracture  = owner.getComponent<FractureBaseComponent>();
        const bool             bFracture  = pFracture != nullptr && pFracture->hasFractureData();
        while ( _stage < stageCount && _damageTaken >= _listStageThreshold[static_cast<size_t>( _stage )] )
        {
            ++_stage;
            const SceneComponent* pScene   = owner.getPrimarySceneComponent();
            const float3          position = pScene != nullptr ? pScene->getWorldPosition() : float3{};
            GimmickUtil::sendCue( owner, hashed_string( _stage >= stageCount ? "Destroyed" : "Stage" ), position, static_cast<float32>( _stage ) );
            if ( bFracture == false )
                continue;
            // 단계마다 조각을 깎고, 마지막 단계는 통째로 부순다.
            const float32 strain = _stage >= stageCount ? _shatterStrain : _stageStrain * static_cast<float32>( _stage ) / static_cast<float32>( stageCount );
            GimmickUtil::breakAtCenter( *pFracture, position, strain, strain * 0.5f );
        }
        pTrigger->setSignal( static_cast<float32>( _stage ) );
        if ( isDestroyed() && bFracture == false )
            GimmickUtil::setBodyActive( owner, false, this );
    }
} // namespace sw

#include "DestructibleComponent.cpp.gen.inl"
