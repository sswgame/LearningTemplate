#include "pch.h"

#include "Engine/World/Character/Hit/MeleeSweepHistory.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    void MeleeHitClaim::write( BitWriter& writer ) const
    {
        writer.writeVarUint( _step );
        writer.writeVarUint( _targetID );
    }

    bool MeleeHitClaim::read( BitReader& reader, MeleeHitClaim& outClaim )
    {
        const uint64 step     = reader.readVarUint();
        const uint64 targetID = reader.readVarUint();
        if ( reader.hasFailed() || step > MathUtil::kMaxUInt32 )
            return false;
        outClaim._step     = static_cast<uint32>( step );
        outClaim._targetID = targetID;
        return true;
    }

    MeleeSweepHistory::MeleeSweepHistory()
        : _listRecord{}
        , _listSpare{}
        , _frame{ 0 }
    {
    }

    MeleeSweepHistory* MeleeSweepHistory::find( const GameObjectManager& manager )
    {
        return manager.findFrameSystem<MeleeSweepHistory>();
    }

    MeleeSweepHistory& MeleeSweepHistory::getOrCreate( GameObjectManager& manager )
    {
        return manager.getOrCreateFrameSystem<MeleeSweepHistory>();
    }

    void MeleeSweepHistory::release( GameObjectManager& manager )
    {
        manager.removeFrameSystem<MeleeSweepHistory>();
    }

    void MeleeSweepHistory::runOnAnyThread( SceneJobContext& /*context*/ )
    {
        ++_frame;
        // 보관 프레임 밖의 기록을 앞에서부터 버린다(기록은 프레임 순으로 쌓인다).
        while ( _listRecord.empty() == false && _frame - _listRecord.front()._frame > kKeepFrameCount )
        {
            _listSpare.push_back( std::move( _listRecord.front() ) );
            _listRecord.pop_front();
        }
    }

    SceneFrameAccess MeleeSweepHistory::getFrameAccess() const
    {
        SceneFrameAccess access{};
        access._writes = { SceneDataType::HitRecord };
        return access;
    }

    void MeleeSweepHistory::record( uint64 attackerID, const MeleeHitParams& params, vector_reference<const float3> listPrevious, vector_reference<const float3> listCurrent )
    {
        SweepRecord entry{ params };
        if ( _listSpare.empty() == false )
        {
            entry = std::move( _listSpare.back() );
            _listSpare.pop_back();
            entry._listPrevious.clear(); // 아래는 길이가 같을 때만 채운다
        }
        entry._attackerID = attackerID;
        entry._frame      = _frame;
        entry._params     = params;
        entry._listCurrent.assign( listCurrent.begin(), listCurrent.end() );
        // 지난 칼날은 길이가 같을 때만 쓴다(`MeleeHit::sweep` 와 같은 규칙).
        if ( listPrevious.size() == listCurrent.size() )
            entry._listPrevious.assign( listPrevious.begin(), listPrevious.end() );
        _listRecord.push_back( std::move( entry ) );
    }

    bool MeleeSweepHistory::tryGetCoveringSegment( const SweepRecord& record, const float3& center, float32 radius, float3& outFrom, float3& outTo )
    {
        const float32 reach        = record._params._radius + radius + kClaimToleranceMeters;
        const float32 reachSquared = reach * reach;
        bool          bFound       = false;
        MeleeHit::forEachBladeSegment( record._listPrevious, record._listCurrent, [&]( const float3& from, const float3& to )
        {
            if ( bFound || float3::getDistanceSquaredToSegment( center, from, to ) > reachSquared )
                return;
            bFound  = true;
            outFrom = from;
            outTo   = to;
        } );
        return bFound;
    }

    const MeleeSweepHistory::SweepRecord* MeleeSweepHistory::findMatchingRecord( uint64 attackerID, const MeleeHitClaim& claim, const float3& targetCenter,
                                                                                 float32 targetRadius, MeleeClaimResult& outResult ) const
    {
        bool bAnySweep = false;
        for ( const SweepRecord& record : _listRecord )
        {
            const uint32 distance = record._params._step > claim._step ? record._params._step - claim._step : claim._step - record._params._step;
            if ( record._attackerID != attackerID || distance > kClaimSlackSteps )
                continue;
            bAnySweep = true;
            float3 from;
            float3 to;
            if ( tryGetCoveringSegment( record, targetCenter, targetRadius, from, to ) == false )
                continue;
            outResult = MeleeClaimResult::Confirmed;
            return &record;
        }
        outResult = bAnySweep ? MeleeClaimResult::OutOfBlade : MeleeClaimResult::NoSweep;
        return nullptr;
    }

    MeleeClaimResult MeleeSweepHistory::verify( uint64 attackerID, const MeleeHitClaim& claim, const float3& targetCenter, float32 targetRadius, MeleeHitParams* pOutParams ) const
    {
        MeleeClaimResult         result  = MeleeClaimResult::NoSweep;
        const SweepRecord* const pRecord = findMatchingRecord( attackerID, claim, targetCenter, targetRadius, result );
        if ( pRecord != nullptr && pOutParams != nullptr )
            *pOutParams = pRecord->_params;
        return result;
    }

    MeleeClaimResult MeleeSweepHistory::claimHit( GameObject& attacker, GameObject& target, const MeleeHitClaim& claim, const float3& targetCenter, float32 targetRadius,
                                                  vector<GameObjectHandle>& inoutListHitTarget ) const
    {
        MeleeClaimResult         result  = MeleeClaimResult::NoSweep;
        const SweepRecord* const pRecord = findMatchingRecord( attacker.getObjectID(), claim, targetCenter, targetRadius, result );
        if ( pRecord == nullptr )
            return result;
        const GameObjectHandle handle = target.getHandle();
        if ( VectorUtil::addUnique( inoutListHitTarget, handle ) == false )
            return result; // 창에서 이미 맞았다 — 서버 스윕이 먼저 닿았다

        const MeleeHitParams& params = pRecord->_params;
        float3                from;
        float3                to;
        (void)tryGetCoveringSegment( *pRecord, targetCenter, targetRadius, from, to ); // 인정한 기록이라 덮는 토막이 있다
        // 맞음은 스윕과 같이 `makeHitInfo` 가 만든다(히트 존 · 배율 · 방향). 바디는 덮은 토막을 지금 씬에 다시 쓸어 표적의 것을 고르고,
        // 되감은 자리와 지금 바디가 어긋나 못 찾으면 바디 없는 맞음이다(존 없음, 배율 1).
        CharacterHitResult rayHit;
        rayHit._pObject = &target;
        rayHit._point   = targetCenter;
        rayHit._bIs2D   = params._bIs2D;
        if ( const GameObjectManager* pManager = attacker.getManager() )
        {
            // shortcut: 서버가 클라이언트의 맞음 주장 하나를 받을 때만 오는 길이고 const 멤버라 그릇을 못 쥔다(병렬 프레임 시스템 안에서 멤버를 쓰면 경합), 주장이 틱마다 쏟아지면 호출자가 그릇을 넘기게 올린다.
            CharacterSweepScratch      scratch;
            vector<CharacterHitResult> listRayHit;
            (void)CharacterHitResult::sweepAll( *pManager, from, to, params._radius, params._layerMask, attacker.getObjectID(), params._bIs2D, scratch, listRayHit );
            for ( const CharacterHitResult& swept : listRayHit )
            {
                if ( swept._pObject == &target )
                {
                    rayHit = swept;
                    break;
                }
            }
        }
        HitInfo hit = CharacterHitResult::makeHitInfo( rayHit, &attacker, to - from, params._damage, params._impulse );
        hit._type   = params._type;
        CharacterHitResult::deliverHit( target, hit );
        return result;
    }
} // namespace sw
