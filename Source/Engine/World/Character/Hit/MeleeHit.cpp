#include "pch.h"

#include "Engine/World/Character/Hit/MeleeHit.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Character/Hit/MeleeSweepHistory.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Smoke/SmokeHoleQueueSubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 토막 하나를 쓸어 새로 걸린 오브젝트를 맞음으로 붙입니다(전달은 하지 않는다). */
        void sweepMeleeSegment( GameObject& attacker, const float3& from, const float3& to, const MeleeHitParams& params, vector<GameObjectHandle>& inoutListHitTarget,
                                MeleeSweepScratch& inoutScratch )
        {
            vector<CharacterHitResult>& listRayHit = inoutScratch._listRayHit;
            listRayHit.clear();
            const GameObjectManager& manager = *attacker.getManager();
            if ( CharacterHitResult::sweepAll( manager, from, to, params._radius, params._layerMask, attacker.getObjectID(), params._bIs2D, inoutScratch._cast, listRayHit ) == 0 )
                return;
            for ( const CharacterHitResult& rayHit : listRayHit )
            {
                const GameObject* pTarget = rayHit._pObject;
                if ( pTarget == nullptr )
                    continue;
                // 공격자 계층(든 무기, 판정 자식)은 맞지 않는다. 바디 필터는 공격자 자신의 바디만 거르므로 계층은 여기서 거른다.
                const GameObjectHandle target = pTarget->getHandle();
                if ( pTarget->isDescendantOf( &attacker ) || VectorUtil::addUnique( inoutListHitTarget, target ) == false )
                    continue;
                MeleeHit& melee  = inoutScratch._listHit.emplace_back();
                melee._target    = target;
                melee._hit       = CharacterHitResult::makeHitInfo( rayHit, &attacker, to - from, params._damage, params._impulse );
                melee._hit._type = params._type;
            }
        }
    } // namespace

    MeleeHitAuthority MeleeHit::getProcessAuthority()
    {
        const NetSessionSubsystem* pSession = engine::EngineScopeUtil::findSubsystem<NetSessionSubsystem>();
        return pSession != nullptr && pSession->getRole() == NetSessionRole::Client ? MeleeHitAuthority::Predicted : MeleeHitAuthority::Authority;
    }

    void MeleeHit::makeBlade( const float3& pointA, const float3& pointB, uint32 sampleCount, vector<float3>& outListPoint )
    {
        // 배포에서도 막는다. 표본 하나면 아래 나눗셈이 0 으로 나눠 NaN 자리를 낸다.
        if ( SW_ENSURE( sampleCount >= 2, "MeleeHit::makeBlade needs two samples or more (got %#)", sampleCount ) == false )
        {
            outListPoint.clear();
            return;
        }
        outListPoint.resize( sampleCount );
        for ( uint32 sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex )
        {
            outListPoint[sampleIndex] = float3::lerp( pointA, pointB, static_cast<float32>( sampleIndex ) / static_cast<float32>( sampleCount - 1 ) );
        }
    }

    uint32 MeleeHit::sweep( GameObject& attacker, vector_reference<const float3> listPrevious, vector_reference<const float3> listCurrent, const MeleeHitParams& params,
                            MeleeHitAuthority authority, vector<GameObjectHandle>& inoutListHitTarget, MeleeSweepScratch& inoutScratch )
    {
        inoutScratch._listHit.clear();
        GameObjectManager* pManager = attacker.getMutableManager();
        if ( pManager == nullptr )
            return 0;
        // 서버의 장부가 켜져 있으면 스윕을 적어 둔다 — 클라이언트의 맞음 주장을 나중에 이 기록으로 확인한다(`MeleeSweepHistory`). 맞지 않은 스윕도 적는다.
        if ( authority == MeleeHitAuthority::Authority )
        {
            MeleeSweepHistory* pHistory = MeleeSweepHistory::find( *pManager );
            if ( pHistory != nullptr )
                pHistory->record( attacker.getObjectID(), params, listPrevious, listCurrent );
        }
        forEachBladeSegment( listPrevious, listCurrent, [&]( const float3& from, const float3& to )
        { sweepMeleeSegment( attacker, from, to, params, inoutListHitTarget, inoutScratch ); } );
        if ( params._bIs2D == false && listCurrent.size() >= 2 ) // 휘두른 칼날이 연막을 밀어낸다
            SmokeHoleQueueSubsystem::addHole( *pManager, SmokeHole::makeSweep( listCurrent.front(), listCurrent.back() ) );

        // 서버 권위: 클라이언트는 찾기만 한다. 전달은 모든 토막을 쓴 뒤에 한다(받는 쪽이 오브젝트를 만들고 지워도 된다).
        const vector<MeleeHit>& listHit = inoutScratch._listHit;
        if ( authority == MeleeHitAuthority::Authority )
        {
            for ( const MeleeHit& hit : listHit )
            {
                GameObject* pTarget = pManager->resolveGameObject( hit._target );
                if ( pTarget != nullptr )
                    CharacterHitResult::deliverHit( *pTarget, hit._hit );
            }
        }
        return static_cast<uint32>( listHit.size() );
    }
} // namespace sw
