#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/LagCompensationHistory.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"

#include "Foundation/Network/Replication/InterpolationBuffer.h"

namespace sw
{
    /** @brief 시각 하나의 앞뒤 프레임입니다. 몸마다 같으므로 `collectAt` 은 한 번만 찾는다. */
    struct LagCompensationHistory::FramePair
    {
        const vector<LagRecord>* _pListLow{ nullptr };
        const vector<LagRecord>* _pListHigh{ nullptr };
        uint32                   _lowTick{ 0 };
        uint32                   _highTick{ 0 };
        float64                  _tick{ 0.0 }; ///< 기억 범위로 자른 시각
    };

    LagCompensationHistory::LagCompensationHistory( int32 capacity )
        : _listFrame{}
    {
        _listFrame.initialize( MathUtil::max( 2, capacity ) );
    }

    void LagCompensationHistory::record( uint32 tick, const vector<LagRecord>& listRecord )
    {
        _listFrame.claim( tick ) = listRecord;
    }

    const LagRecord* LagCompensationHistory::findRecord( const vector<LagRecord>& listRecord, uint32 netObjectID )
    {
        return VectorUtil::findBy<&LagRecord::_netObjectID>( listRecord, netObjectID );
    }

    bool LagRecord::mayIntersect( const Ray& ray, float32 maxDistance ) const
    {
        constexpr float32 kBodyMargin = 0.5f; // 바디 중심에서 셰이프 끝까지(머리 · 몸통 · 팔다리가 이 안이다)
        float3            center      = _position + float3{ 0.0f, _height * 0.5f, 0.0f };
        float32           radius      = MathUtil::max( _radius, _height * 0.5f );
        for ( const RigidTransform& body : _listBody )
        {
            radius = MathUtil::max( radius, float3::getDistance( body._position, center ) + kBodyMargin );
        }
        float32 distance = 0.0f;
        return Ray::intersectSphere( ray, center, radius, maxDistance, distance );
    }

    optional<LagCompensationHistory::FramePair> LagCompensationHistory::findFrames( float64 tick ) const
    {
        if ( _listFrame.hasNewest() == false )
            return nullopt;
        const uint32        newestTick = _listFrame.getNewest();
        const uint32        oldestTick = _listFrame.computeOldest();
        optional<FramePair> frames{ std::in_place };
        frames->_tick      = MathUtil::clamp( tick, static_cast<float64>( oldestTick ), static_cast<float64>( newestTick ) );
        frames->_lowTick   = static_cast<uint32>( frames->_tick ); // 기억 범위(uint32 틱)로 잘랐다
        frames->_highTick  = MathUtil::min( newestTick, frames->_lowTick + 1u );
        frames->_pListLow  = _listFrame.find( frames->_lowTick );
        frames->_pListHigh = _listFrame.find( frames->_highTick );
        return frames;
    }

    bool LagCompensationHistory::trySampleAt( float64 tick, uint32 netObjectID, LagRecord& outRecord ) const
    {
        const optional<FramePair> frames = findFrames( tick );
        if ( frames.has_value() == false )
            return false;
        const LagRecord* pLowRecord  = frames->_pListLow != nullptr ? findRecord( *frames->_pListLow, netObjectID ) : nullptr;
        const LagRecord* pHighRecord = frames->_pListHigh != nullptr ? findRecord( *frames->_pListHigh, netObjectID ) : nullptr;
        return tryInterpolate( *frames, pLowRecord, pHighRecord, outRecord );
    }

    bool LagCompensationHistory::tryInterpolate( const FramePair& frames, const LagRecord* pLowRecord, const LagRecord* pHighRecord, LagRecord& outRecord )
    {
        NetSampleRatio ratio = NetSampleRatio::make( frames._lowTick, frames._highTick, frames._tick );
        if ( ratio.isPresent( pLowRecord != nullptr, pHighRecord != nullptr ) == false )
            return false;
        if ( pLowRecord == nullptr || pHighRecord == nullptr )
        {
            outRecord = pLowRecord != nullptr ? *pLowRecord : *pHighRecord;
            return true;
        }
        ratio.breakAt( pLowRecord->_teleportCount, pHighRecord->_teleportCount );
        ratio.breakAt( pLowRecord->_frameNumber, pHighRecord->_frameNumber ); // 바닥을 옮겨 탄 두 자리는 기준이 다르다
        outRecord              = *pLowRecord;
        outRecord._frameNumber = ratio.choose( pLowRecord->_frameNumber, pHighRecord->_frameNumber );
        outRecord._position    = ratio.interpolate( pLowRecord->_position, pHighRecord->_position );
        if ( pLowRecord->_listBody.size() != pHighRecord->_listBody.size() )
        {
            outRecord._listBody = ratio.choose( pLowRecord->_listBody, pHighRecord->_listBody ); // 바디가 다시 만들어졌다 — 이을 짝이 없다
            return true;
        }
        for ( size_t bodyIndex = 0; bodyIndex < outRecord._listBody.size(); ++bodyIndex )
        {
            outRecord._listBody[bodyIndex]._position = ratio.interpolate( pLowRecord->_listBody[bodyIndex]._position, pHighRecord->_listBody[bodyIndex]._position );
            outRecord._listBody[bodyIndex]._rotation = ratio.interpolate( pLowRecord->_listBody[bodyIndex]._rotation, pHighRecord->_listBody[bodyIndex]._rotation );
        }
        return true;
    }

    void LagCompensationHistory::collectAt( float64 tick, uint32 ignoreNetObjectID, vector<LagRecord>& outListRecord ) const
    {
        const vector<LagRecord>*  pListNewest = _listFrame.hasNewest() ? _listFrame.find( _listFrame.getNewest() ) : nullptr;
        const optional<FramePair> found       = pListNewest != nullptr ? findFrames( tick ) : nullopt;
        if ( found.has_value() == false )
        {
            outListRecord.clear();
            return;
        }
        const FramePair& frames = *found;
        // 몸은 틱마다 같은 순서로 쌓이므로 앞 몸의 다음 칸부터 찾는다(할당 없이 몸 수에 비례). 순서가 깨지면(몸이 생기거나 쓰러짐) 그 자리만 findRecord 로 처음부터 찾는다.
        // 받는 목록의 원소에 바로 쓴다 — 원소마다 든 바디 목록이 용량을 이어 써, 같은 목록으로 되감기를 되풀이하는 쪽은 몸 수만큼 할당하지 않는다.
        size_t lowCursor    = 0;
        size_t highCursor   = 0;
        size_t writtenCount = 0;
        for ( const LagRecord& current : *pListNewest )
        {
            if ( current._netObjectID == ignoreNetObjectID )
                continue;
            const LagRecord* pLowRecord  = findRecordFrom( frames._pListLow, lowCursor, current._netObjectID );
            const LagRecord* pHighRecord = findRecordFrom( frames._pListHigh, highCursor, current._netObjectID );
            if ( outListRecord.size() <= writtenCount )
                outListRecord.emplace_back();
            if ( tryInterpolate( frames, pLowRecord, pHighRecord, outListRecord[writtenCount] ) )
                ++writtenCount;
        }
        outListRecord.resize( writtenCount );
    }

    const LagRecord* LagCompensationHistory::findRecordFrom( const vector<LagRecord>* pListFrame, size_t& inoutCursor, uint32 netObjectID )
    {
        if ( pListFrame == nullptr )
            return nullptr;
        const LagRecord* pFound = inoutCursor < pListFrame->size() && ( *pListFrame )[inoutCursor]._netObjectID == netObjectID ? &( *pListFrame )[inoutCursor] : findRecord( *pListFrame, netObjectID );
        if ( pFound != nullptr )
            inoutCursor = static_cast<size_t>( pFound - pListFrame->data() ) + 1;
        return pFound;
    }

    bool LagCompensationHistory::intersectBody( const LagRecord& body, const Ray& ray, float32& outDistance )
    {
        // 키가 지름 이하면 축 길이가 0 인 캡슐(바닥 반구 하나)이다. 키가 없으면 자리 자체가 구의 중심이다.
        const float3 bottom   = body._height <= 0.0f ? body._position : body._position + float3{ 0.0f, body._radius, 0.0f };
        const float3 top      = body._position + float3{ 0.0f, MathUtil::max( body._height - body._radius, body._radius ), 0.0f };
        float32      distance = 0.0f;
        const bool   bHit     = body._height <= 0.0f ? Ray::intersectSphere( ray, bottom, body._radius, MathUtil::kMaxFloat, distance )
                                                     : Ray::intersectCapsule( ray, bottom, top, body._radius, MathUtil::kMaxFloat, distance );
        if ( bHit == false || distance <= 0.0f )
            return false; // Ray 는 출발점이 몸 안이면 거리 0 으로 맞았다고 한다 — 몸 안에서 쏜 광선은 그 몸을 맞히지 않는다
        outDistance = distance;
        return true;
    }

    void LagCompensationHistory::collectTouched( const vector<LagRecord>& listRecord, const float3& start, const float3& end, float32 radius, vector<uint32>& outListNetObjectID )
    {
        for ( const LagRecord& past : listRecord )
        {
            const float3  bottom     = past._height > 0.0f ? past._position + float3{ 0.0f, past._radius, 0.0f } : past._position;
            const float32 axisLength = MathUtil::max( 0.0f, past._height - past._radius * 2.0f );
            const float32 reach      = past._radius + radius;
            if ( float3::getDistanceSquaredBetweenSegments( start, end, bottom, bottom + float3{ 0.0f, axisLength, 0.0f } ) <= reach * reach )
                outListNetObjectID.push_back( past._netObjectID );
        }
    }
} // namespace sw
