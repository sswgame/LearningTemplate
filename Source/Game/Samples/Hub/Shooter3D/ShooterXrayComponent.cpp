#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterXrayComponent.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Gameplay/UserSettings/UserSettingsVariables.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Combat/Killcam/KillcamComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"

namespace sw
{
    namespace
    {
        struct ShooterXrayComponentInternal
        {
            /** @brief 이보다 짧은 뼈(손가락 · 소켓 본)는 그리지 않는다 — 트레이서 풀을 눈에 안 보이는 조각이 먹는다. */
            static constexpr float32 kMinBoneLength = 0.08f;

            /** @brief @p body 의 뼈대 메시를 보이거나 숨깁니다. */
            static void showBody( const GameObject& body, bool bVisible )
            {
                body.forEachComponentOfType<SkeletalMeshComponent>( [bVisible]( SkeletalMeshComponent* pMesh )
                { pMesh->setVisible( bVisible ); } );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    ShooterXrayComponent::ShooterXrayComponent( GameObject& owner )
        : GameComponent{ owner }
    {
    }

    void ShooterXrayComponent::onEndPlay()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
            hide( *pManager );
        GameComponent::onEndPlay();
    }

    void ShooterXrayComponent::onTick( TickContext& context )
    {
        GameComponent::onTick( context );
        const KillcamComponent* pKillcam  = getOwner().getComponent<KillcamComponent>();
        const bool              bHolding  = pKillcam != nullptr && pKillcam->isPlaying() && pKillcam->getPose()._phase == KillcamPhase::HitHold;
        const bool              bShowGore = GameplayUserSettingVariables::isGoreEnabled();
        const int32             wanted    = bHolding && bShowGore ? pKillcam->getPose()._hitIndex : kNoHit;
        if ( wanted == _wantedHit )
            return;
        _wantedHit = wanted;
        context.deferPostTickOnComponent( *this, []( ShooterXrayComponent& self )
        { self.flushView(); } );
    }

    void ShooterXrayComponent::flushView()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        hide( *pManager );
        const KillcamComponent* pKillcam = getOwner().getComponent<KillcamComponent>();
        if ( pKillcam == nullptr || _wantedHit < 0 )
            return;
        const vector<KillcamHit>& listHit = pKillcam->getPlayingShot().getHits();
        const size_t              index   = static_cast<size_t>( _wantedHit );
        if ( index >= listHit.size() || listHit[index]._listBoneSegment.empty() )
            return;
        show( *pManager, listHit[index], pKillcam->getPlayingShot().getDirection(), pKillcam->getSettings()._hitHold );
    }

    void ShooterXrayComponent::show( GameObjectManager& manager, const KillcamHit& hit, const float3& direction, Duration lifetime )
    {
        using Internal                      = ShooterXrayComponentInternal;
        ShooterGameModeComponent* pGameMode = findMutableGameMode<ShooterGameModeComponent>( manager );
        if ( pGameMode == nullptr )
            return;
        const GameObject* pTarget = manager.resolveGameObject( hit._target );
        if ( pTarget != nullptr )
        {
            Internal::showBody( *pTarget, false );
            _hiddenBody = hit._target;
        }
        const vector<float3>& listPoint = hit._listBoneSegment;
        const float3          exit      = hit._position + direction * _breakDepth;
        for ( size_t index = 0; index + 1 < listPoint.size(); index += 2 )
        {
            const float3& from = listPoint[index];
            const float3& to   = listPoint[index + 1];
            if ( float3::getDistance( from, to ) < Internal::kMinBoneLength )
                continue;
            const bool bBroken = isBroken( hit._position, exit, from, to, _breakRadius );
            pGameMode->spawnTracer( from, to, _boneWidth, bBroken ? _brokenColor : _boneColor, lifetime );
            ++_boneCount;
            _brokenCount += bBroken ? 1 : 0;
        }
        for ( const ShooterXrayOrgan& organ : _listOrgan )
        {
            if ( organ._zone == hit._zone )
                pGameMode->spawnEffect( hit._position, organ._radius * 2.0f, organ._color, lifetime ); // 구 메시의 배율은 지름이다
        }
    }

    void ShooterXrayComponent::hide( GameObjectManager& manager )
    {
        const GameObject* pTarget = _hiddenBody.isValid() ? manager.resolveGameObject( _hiddenBody ) : nullptr;
        if ( pTarget != nullptr )
            ShooterXrayComponentInternal::showBody( *pTarget, true );
        _hiddenBody  = GameObjectHandle{};
        _boneCount   = 0;
        _brokenCount = 0;
    }
} // namespace sw
