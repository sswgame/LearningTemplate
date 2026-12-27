#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Client/RTSUnitViewComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/Component/MeshImpostorComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Client/RTSBattlefieldViewComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Client/RTSCommandInputComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Component/RTSGameModeComponent.h"

namespace sw
{
    namespace
    {
        constexpr float32 kResourceMinHeight   = 0.4f; ///< 남은 자원 · 건설 진행을 높이로 보인다
        constexpr float32 kResourceHeightRange = 0.6f;
        constexpr float32 kBuildMinHeight      = 0.2f;
        constexpr float32 kBuildHeightRange    = 0.8f;
    } // namespace

    RTSUnitViewComponent::RTSUnitViewComponent( GameObject& owner )
        : GameComponent{ owner }
        , _lastPosition{ 0.0f, 0.0f, 0.0f }
        , _unitID{}
        , _modelWidth{ 1.0f }
        , _yaw{ MathUtil::kPi }
        , _bPlaced{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    SpawnStateReset RTSUnitViewComponent::resetToSpawnState()
    {
        if ( _bPlaced == SW_TRUE )
        {
            MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
            if ( pMesh != nullptr )
                pMesh->setVisible( false ); // 자리를 맞추며 보이게 한 것이다 — 맞추기 전에는 숨어 있다
        }
        _lastPosition = float3{ 0.0f, 0.0f, 0.0f };
        _unitID       = RTSUnitID{};
        _modelWidth   = 1.0f;
        _yaw          = MathUtil::kPi;
        _bPlaced      = SW_FALSE;
        return SpawnStateReset::Reset;
    }

    void RTSUnitViewComponent::assignUnit( GameObjectHandle gameMode, RTSUnitID unitID, float32 modelWidth )
    {
        linkGameMode( gameMode );
        _unitID     = unitID;
        _modelWidth = modelWidth > 0.0f ? modelWidth : 1.0f;
        _yaw        = MathUtil::kPi; // 처음엔 카메라(남쪽) 쪽을 본다
        _bPlaced    = SW_FALSE;
    }

    float32 RTSUnitViewComponent::measureViewLag() const
    {
        const GameObjectManager* pManager       = findManager();
        const MeshComponent*     pMesh          = getOwner().getComponent<MeshComponent>();
        const bool               bNotMeasurable = pManager == nullptr || pMesh == nullptr || _bPlaced == SW_FALSE;
        if ( bNotMeasurable )
            return -1.0f;
        const RTSGameModeComponent* pGameMode = findGameMode<RTSGameModeComponent>();
        const RTSUnit*              pUnit     = pGameMode != nullptr ? pGameMode->getWorld().findUnit( _unitID ) : nullptr;
        if ( pUnit == nullptr )
            return -1.0f;
        const float3 shown = pManager->getWorldOrigin().toAbsolute( pMesh->getLocalPosition() ); // RTS 월드는 절대 자리다
        return float3::getHorizontalDistance( shown, pUnit->_position );
    }

    optional<float32> RTSUnitViewComponent::findViewLagMax()
    {
        const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
        if ( pManager == nullptr )
            return nullopt;
        float32 lagMax        = 0.0f;
        uint32  measuredCount = 0;
        for ( const RTSUnitViewComponent* pView : pManager->getComponentRegistry().getAll<RTSUnitViewComponent>() )
        {
            const float32 lag = pView->measureViewLag();
            if ( lag < 0.0f )
                continue;
            lagMax = MathUtil::max( lagMax, lag );
            ++measuredCount;
        }
        if ( measuredCount == 0 )
            return nullopt;
        return lagMax;
    }

    void RTSUnitViewComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh == nullptr )
            return;
        const GameObject* const                  pDirectorObject = context.getManager().resolveGameObject( getGameMode() );
        const RTSGameModeComponent* const        pGameMode       = pDirectorObject != nullptr ? pDirectorObject->getTickSafeComponent<RTSGameModeComponent>() : nullptr;
        const RTSBattlefieldViewComponent* const pBattlefield    = pDirectorObject != nullptr ? pDirectorObject->getTickSafeComponent<RTSBattlefieldViewComponent>() : nullptr;
        const RTSUnit* const                     pUnit           = pGameMode != nullptr ? pGameMode->getWorld().findUnit( _unitID ) : nullptr;
        if ( pUnit == nullptr || pBattlefield == nullptr )
            return;

        // 크기 · 자리 — 모델 바닥이 원점이다. 건물은 지은 만큼 솟고, 광물은 남은 만큼 낮아진다. 공중 유닛은 떠 있다.
        const RTSUnitDef& def = *pUnit->_pDef;
        float3            position{};
        float3            scale{};
        if ( pUnit->isResource() || pUnit->isBuilding() )
        {
            const float32 size   = static_cast<float32>( def._footprint ) * _footprintFill / _modelWidth;
            float32       height = 1.0f;
            if ( pUnit->isResource() && def._bNeedsExtractor == false )
                height = kResourceMinHeight + kResourceHeightRange * ( def._resourceAmount > 0 ? static_cast<float32>( pUnit->_resourceLeft ) / static_cast<float32>( def._resourceAmount ) : 1.0f );
            else if ( pUnit->isBuilding() )
                height = kBuildMinHeight + kBuildHeightRange * MathUtil::clamp( pUnit->_buildProgress, 0.0f, 1.0f );
            scale    = float3{ size, size * height, size };
            position = float3{ pUnit->_position._x, 0.0f, pUnit->_position._z };
        }
        else
        {
            const float32 size = def._radius * 2.0f * _unitFill / _modelWidth;
            scale              = float3{ size, size, size };
            position           = float3{ pUnit->_position._x, def._bAir != SW_FALSE ? _airHeight : 0.0f, pUnit->_position._z };
        }
        // 움직이는 유닛은 움직인 쪽을 본다(키트 모델의 앞이 +Z). 멈추면 마지막 방향을 지킨다.
        const float32 moveX       = position._x - _lastPosition._x;
        const float32 moveZ       = position._z - _lastPosition._z;
        const bool    bMovingUnit = _bPlaced == SW_TRUE && pUnit->isBuilding() == false && pUnit->isResource() == false;
        if ( bMovingUnit && moveX * moveX + moveZ * moveZ > MathUtil::kEpsilon )
            _yaw = OrientationUtil::computeYaw( float3{ moveX, 0.0f, moveZ } );
        _lastPosition = position;
        pMesh->setZeroOriginPosition( position ); // RTS 월드는 절대 자리다
        pMesh->setLocalScale( scale );
        pMesh->setLocalRotation( float3{ 0.0f, _yaw, 0.0f } );
        const RTSCommandInputComponent* const pCommandInput = pDirectorObject->getTickSafeComponent<RTSCommandInputComponent>(); // 사람 명령이 없는 디렉터에는 없다
        const bool                            bSelected     = pCommandInput != nullptr && pCommandInput->isSelected( _unitID );
        const shared_ptr<MaterialInstance>&   look          = pBattlefield->findUnitVisual( *pUnit, bSelected );
        if ( look != nullptr )
            pMesh->setMaterialInstance( look ); // 같은 모습이면 메시가 거른다
        MeshImpostorComponent* const pImpostor = getOwner().getComponent<MeshImpostorComponent>();
        if ( pImpostor != nullptr )
            pImpostor->setTint( pBattlefield->computeUnitTint( *pUnit, bSelected ) );
        if ( _bPlaced == SW_FALSE )
        {
            pMesh->setVisible( true );
            _bPlaced = SW_TRUE;
        }
    }
} // namespace sw
