#include "pch.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/Duration.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Foundation/WorldOrigin.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"
#include "Engine/Object/GameObject/Tick/TickTurn.h"
#include "Engine/Reflection/ReflectionMacros.h"

#include "GameFramework/GameFrameworkExports.h"
#include "GameFramework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "GameFramework/Runtime/World/Query/WorldQuery.h"

namespace sw
{
    /**
     * @class PushBlockComponent
     * @brief 한 셀 단위로 미는 블록입니다(젤다, 소코반). `push( 방향 )` 은 방향을 가장 가까운 축으로 맞추고, 한 셀 앞이 비어 있으면(`WorldQuery` 광선으로 확인) `_moveTimeSeconds` 동안 블록을 옮깁니다.
     * @details 같은 오브젝트의 `InteractableComponent`(Push)를 끝내면 끝낸 쪽에서 블록 방향으로 민다(완료 알림). 2D 는 `_bPlanar2D`(XY 축)를 켠다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Push Block", Tooltip = "Grid-snapped block pushed one cell at a time if the cell ahead is free" )
    class PushBlockComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr float32 kTickInterval = constant::time::kDefaultFixedStepSeconds; ///< 고정 걸음마다 한 번 — 지연 · 간격을 걸음 수로 센다(프레임 시간과 무관하게 같은 걸음)

        PushBlockComponent();
        ~PushBlockComponent() override = default;

        /** @brief 같은 오브젝트의 상호작용 완료를 듣습니다. */
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        /** @brief 한 스텝(60 Hz)입니다. */
        void stepOnce();
        /** @brief @p direction 에서 가장 가까운 축으로 한 셀 밉니다. 움직이는 중이거나 막혀 있으면 false 입니다. */
        [[nodiscard]] bool push( const float3& direction );
        bool               isMoving() const { return _stepsLeft > 0; }

    private:
        /** @brief 상호작용(Push)을 끝낸 쪽에서 블록 방향으로 밉니다. */
        void handleUsed( const GameObject& user );

    private:
        Subscription _usedSubscription; ///< 상호작용 완료 구독(`handleUsed`)
        PROPERTY( Category = "Push", DisplayName = "Cell Size", Min = 0.01, Units = m )
        float32 _cellSize;
        PROPERTY( Category = "Push", DisplayName = "Move Time", Min = 0.0 )
        Duration _moveTimeSeconds;
        PROPERTY( Category = "Push", DisplayName = "Planar 2D", Tooltip = "Push along X/Y instead of X/Z" )
        bool _bPlanar2D;
        PROPERTY( RuntimeState, Category = "Push", DisplayName = "From", Tooltip = "Runtime: absolute position of the cell the move started from", Units = m )
        float3 _from;
        PROPERTY( RuntimeState, Category = "Push", DisplayName = "To", Tooltip = "Runtime: absolute position of the cell the move ends at", Units = m )
        float3 _to;
        PROPERTY( RuntimeState, Category = "Push", DisplayName = "Steps Left", Tooltip = "Runtime" )
        int32 _stepsLeft;
        PROPERTY( RuntimeState, Category = "Push", DisplayName = "Move Steps", Tooltip = "Runtime" )
        int32 _moveSteps;
    };

    PushBlockComponent::PushBlockComponent()
        : _cellSize{ 1.0f }
        , _moveTimeSeconds{ Duration::fromMilliseconds( 300 ) }
        , _bPlanar2D{ false }
        , _from{}
        , _to{}
        , _stepsLeft{ 0 }
        , _moveSteps{ 0 }
    {
    }

    bool PushBlockComponent::push( const float3& direction )
    {
        GameObject*              pOwner      = getOwner();
        const GameObjectManager* pManager    = pOwner != nullptr ? pOwner->getManager() : nullptr; // 광선 읽기만 한다
        SceneComponent*          pScene      = pOwner != nullptr ? pOwner->getPrimarySceneComponent() : nullptr;
        const bool               bCannotMove = pManager == nullptr || pScene == nullptr || isMoving();
        if ( bCannotMove )
            return false;
        // 가장 가까운 축 하나로 맞춘다. 3D 는 X/Z, 2D 는 X/Y 축을 쓴다.
        const float32 along  = direction._x;
        const float32 across = _bPlanar2D ? direction._y : direction._z;
        float3        cellStep{};
        if ( MathUtil::abs( along ) >= MathUtil::abs( across ) && along != 0.0f )
            cellStep._x = along > 0.0f ? _cellSize : -_cellSize;
        else if ( across != 0.0f && _bPlanar2D )
            cellStep._y = across > 0.0f ? _cellSize : -_cellSize;
        else if ( across != 0.0f )
            cellStep._z = across > 0.0f ? _cellSize : -_cellSize;
        else
            return false;
        const float3 from = pScene->getWorldPosition();
        WorldRayHit  hit;
        if ( WorldQuery::raycast( *pManager, from, from + cellStep, pOwner->getObjectID(), hit ) )
            return false;
        _from      = pManager->getWorldOrigin().toAbsolute( from ); // 저장하는 자리라 절대다 — 되돌릴 때의 원점이 다를 수 있다
        _to        = pManager->getWorldOrigin().toAbsolute( from + cellStep );
        _moveSteps = TickTurn::secondsToIntervalCount( kTickInterval, static_cast<float32>( _moveTimeSeconds.toSeconds() ), 1 );
        _stepsLeft = _moveSteps;
        return true;
    }

    void PushBlockComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _usedSubscription = InteractableComponent::listenCompleted<&PushBlockComponent::handleUsed>( *this ); // 상호작용이 없는 블록은 코드(`push`)가 민다
    }

    void PushBlockComponent::handleUsed( const GameObject& user )
    {
        const SceneComponent* pScene  = getOwner() != nullptr ? getOwner()->getPrimarySceneComponent() : nullptr;
        const SceneComponent* pPusher = user.getPrimarySceneComponent();
        if ( pScene != nullptr && pPusher != nullptr )
            (void)push( pScene->getWorldPosition() - pPusher->getWorldPosition() ); // 막혔거나 움직이는 중이면 밀리지 않을 뿐이다
    }

    void PushBlockComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const int32 stepCount = context.getIntervalCount();
        for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            stepOnce();
        }
    }

    void PushBlockComponent::stepOnce()
    {
        SceneComponent* pScene = getOwner() != nullptr ? getOwner()->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr )
            return;
        if ( _stepsLeft <= 0 )
            return;
        --_stepsLeft;
        const float32 alpha = 1.0f - static_cast<float32>( _stepsLeft ) / static_cast<float32>( MathUtil::max( 1, _moveSteps ) );
        pScene->setWorldPosition( getOwner()->getManager()->getWorldOrigin().toLocal( float3::lerp( _from, _to, alpha ) ) );
    }
} // namespace sw

#include "PushBlockComponent.cpp.gen.inl"
