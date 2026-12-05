#include "pch.h"

#include "Engine/Character/Hit/MeleeSweepHistory.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Character/Hit/CharacterRayHit.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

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
        , _frame{ 0 }
    {
    }

    MeleeSweepHistory* MeleeSweepHistory::find( const GameObjectManager& manager )
    {
        // 이 키로는 이 타입만 붙인다(`getOrCreate`).
        return static_cast<MeleeSweepHistory*>( manager.findFrameSystem( hashed_string( kFrameSystemKey ) ) );
    }

    MeleeSweepHistory& MeleeSweepHistory::getOrCreate( GameObjectManager& manager )
    {
        MeleeSweepHistory* pLedger = find( manager );
        if ( pLedger != nullptr )
            return *pLedger;
        unique_ptr<MeleeSweepHistory> ledger = make_unique<MeleeSweepHistory>();
        pLedger                              = ledger.get();
        const bool bAdded                    = manager.addFrameSystem( hashed_string( kFrameSystemKey ), std::move( ledger ) );
        SW_ASSERT( bAdded ); // 같은 키가 없음을 바로 위에서 보았다
        (void)bAdded;
        return *pLedger;
    }

    void MeleeSweepHistory::release( GameObjectManager& manager )
    {
        if ( find( manager ) != nullptr )
            manager.removeFrameSystem( hashed_string( kFrameSystemKey ) );
    }

    void MeleeSweepHistory::runOnAnyThread( SceneJobContext& context )
    {
        (void)context;
        ++_frame;
        // 보관 프레임 밖의 기록을 앞에서부터 버린다(기록은 프레임 순으로 쌓인다).
        size_t dropCount = 0;
        while ( dropCount < _listRecord.size() && _frame - _listRecord[dropCount]._frame > kKeepFrameCount )
        {
            ++dropCount;
        }
        if ( dropCount > 0 )
            _listRecord.erase( _listRecord.begin(), _listRecord.begin() + static_cast<std::ptrdiff_t>( dropCount ) );
    }

    SceneFrameAccess MeleeSweepHistory::getFrameAccess() const
    {
        SceneFrameAccess access{};
        access._writes = { SceneDataKind::HitRecord };
        return access;
    }

    void MeleeSweepHistory::record( uint64 attackerID, const MeleeHitParams& params, vector_reference<const float3> listPrevious, vector_reference<const float3> listCurrent )
    {
        SweepRecord& entry = _listRecord.emplace_back();
        entry._attackerID  = attackerID;
        entry._frame       = _frame;
        entry._params      = params;
        entry._listCurrent.assign( listCurrent.begin(), listCurrent.end() );
        // 지난 칼날은 길이가 같을 때만 쓴다(`MeleeHit::sweep` 와 같은 규칙).
        if ( listPrevious.size() == listCurrent.size() )
            entry._listPrevious.assign( listPrevious.begin(), listPrevious.end() );
    }

    namespace
    {
        /** @brief 점 @p point 에서 선분 @p from → @p to 까지의 거리 제곱입니다. */
        float32 computeDistanceSquaredToSegment( const float3& point, const float3& from, const float3& to )
        {
            const float3  segment       = to - from;
            const float32 segmentLength = segment.getLengthSquared();
            float32       along         = 0.0f;
            if ( segmentLength > MathUtil::kEpsilon * MathUtil::kEpsilon )
                along = MathUtil::clamp( ( point - from ).dot( segment ) / segmentLength, 0.0f, 1.0f );
            return ( point - ( from + segment * along ) ).getLengthSquared();
        }
    } // namespace

    bool MeleeSweepHistory::tryFindCoveringSegment( const SweepRecord& record, const float3& center, float32 radius, float3& outFrom, float3& outTo )
    {
        const float32 reach        = record._params._radius + radius + kClaimToleranceMeters;
        const float32 reachSquared = reach * reach;
        bool          bFound       = false;
        MeleeHit::forEachBladeSegment( record._listPrevious, record._listCurrent, [&]( const float3& from, const float3& to )
        {
            if ( bFound || computeDistanceSquaredToSegment( center, from, to ) > reachSquared )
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
            if ( tryFindCoveringSegment( record, targetCenter, targetRadius, from, to ) == false )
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
        if ( VectorUtil::contains( inoutListHitTarget, handle ) )
            return result; // 창에서 이미 맞았다 — 서버 스윕이 먼저 닿았다
        inoutListHitTarget.push_back( handle );

        const MeleeHitParams& params = pRecord->_params;
        float3                from;
        float3                to;
        (void)tryFindCoveringSegment( *pRecord, targetCenter, targetRadius, from, to ); // 인정한 기록이라 덮는 토막이 있다
        // 맞음은 스윕과 같이 `makeHitInfo` 가 만든다(히트 존 · 배율 · 방향). 바디는 덮은 토막을 지금 씬에 다시 쓸어 표적의 것을 고르고,
        // 되감은 자리와 지금 바디가 어긋나 못 찾으면 바디 없는 맞음이다(존 없음, 배율 1).
        CharacterRayHit rayHit;
        rayHit._pObject = &target;
        rayHit._point   = targetCenter;
        rayHit._bIs2D   = params._bIs2D;
        if ( const GameObjectManager* pManager = attacker.getManager() )
        {
            vector<CharacterRayHit> listRayHit;
            (void)CharacterRayHit::sweepAll( *pManager, from, to, params._radius, params._layerMask, attacker.getObjectID(), params._bIs2D, listRayHit );
            for ( const CharacterRayHit& swept : listRayHit )
            {
                if ( swept._pObject == &target )
                {
                    rayHit = swept;
                    break;
                }
            }
        }
        HitInfo hit = CharacterRayHit::makeHitInfo( rayHit, &attacker, to - from, params._damage, params._impulse );
        hit._kind   = params._kind;
        CharacterRayHit::deliverHit( target, hit );
        return result;
    }
} // namespace sw
