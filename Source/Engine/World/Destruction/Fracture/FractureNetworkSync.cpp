#include "pch.h"

#include "Engine/World/Destruction/Fracture/FractureNetworkSync.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/World/Destruction/Fracture/FractureSettings.h"

namespace sw
{
    static_assert( FractureNetworkSync::kMaxDriveTargets == FractureSettings::kMaxPieceCount, "a fracture has at most one group per piece" );

    FractureNetworkSync::FractureNetworkSync()
        : _driveMutex{}
        , _listPendingDriveTarget{}
        , _mapPendingDriveSlot{}
        , _listRecentHash{}
    {
    }

    void FractureNetworkSync::recordStateHash( uint32 eventCount, uint64 hash )
    {
        // 받는 쪽 컴포넌트만 처음 기록할 때 슬롯을 잡는다. 권한 쪽이나 파괴를 받지 않는 컴포넌트는 슬롯을 갖지 않는다.
        if ( _listRecentHash.getCapacity() != static_cast<int32>( kRecentHashCount ) )
            _listRecentHash.initialize( static_cast<int32>( kRecentHashCount ) );
        _listRecentHash.claim( eventCount ) = hash;
    }

    bool FractureNetworkSync::tryGetStateHash( uint32 eventCount, uint64& outHash ) const
    {
        const uint64* pHash = _listRecentHash.find( eventCount );
        if ( pHash == nullptr )
            return false;
        outHash = *pHash;
        return true;
    }

    bool FractureNetworkSync::queueDriveTarget( const FractureGroupPose& target )
    {
        scoped_lock<mutex> lock{ _driveMutex };
        const auto         slotIt = _mapPendingDriveSlot.find( target._groupID );
        if ( slotIt != _mapPendingDriveSlot.end() )
        {
            _listPendingDriveTarget[slotIt->second] = target; // 같은 그룹의 목표는 자리를 지켜 바꾼다(용량을 쓰지 않는다)
            return true;
        }
        if ( _listPendingDriveTarget.size() >= kMaxDriveTargets )
            return false;
        _mapPendingDriveSlot.emplace( target._groupID, static_cast<uint32>( _listPendingDriveTarget.size() ) );
        _listPendingDriveTarget.push_back( target );
        return true;
    }

    void FractureNetworkSync::takeDriveTargets( vector<FractureGroupPose>& outListTarget )
    {
        outListTarget.clear();
        scoped_lock<mutex> lock{ _driveMutex };
        outListTarget.swap( _listPendingDriveTarget ); // 꺼내는 쪽이 준 버퍼의 용량을 다음 쌓기가 쓴다
        _mapPendingDriveSlot.clear();
    }

    void FractureNetworkSync::writeSnapshot( const vector<uint8>& stateBytes, const vector<FractureGroupPose>& listPose, vector<uint8>& outBytes )
    {
        BitWriter writer;
        kFormat.write( writer );
        writer.writeBlob( stateBytes.data(), static_cast<int32>( stateBytes.size() ) );
        writer.writeVarUint( listPose.size() );
        for ( const FractureGroupPose& pose : listPose )
        {
            writer.writeVarUint( pose._groupID );
            writer.writeBits( pose._bGone == SW_TRUE ? 1u : 0u, 1 );
            if ( pose._bGone == SW_TRUE )
                continue;
            writer.writeFloat3( pose._position );
            writer.writeFloat( pose._rotation._x );
            writer.writeFloat( pose._rotation._y );
            writer.writeFloat( pose._rotation._z );
            writer.writeFloat( pose._rotation._w );
        }
        outBytes = writer.releaseBytes();
    }

    ReadResult FractureNetworkSync::readSnapshot( const vector<uint8>& bytes, vector<uint8>& outStateBytes, vector<FractureGroupPose>& outListPose )
    {
        outStateBytes.clear();
        outListPose.clear();
        if ( bytes.size() > kMaxSnapshotBytes )
            return ReadResult::Invalid;
        BitReader reader( bytes.data(), static_cast<int32>( bytes.size() ) );
        if ( kFormat.check( reader ).has_value() == false )
            return ReadResult::Invalid;
        // 상태 바이트의 상한은 남은 바이트다(전체 길이는 위에서 `kMaxSnapshotBytes` 로 막았다).
        if ( reader.readBlob( outStateBytes, reader.getBitsRemaining() / 8 ) == false || outStateBytes.empty() )
        {
            outStateBytes.clear();
            return ReadResult::Invalid;
        }
        // 그룹마다 하나(상한 `kMaxDriveTargets`)이고 `collectGroupPoses` 는 번호 오름차순으로 쓴다 — 개수가 넘치거나 번호가 겹치거나 순서가 다르면 꾸민 바이트다. 번호 0 도 여기서 걸린다.
        const uint64 poseCount = reader.readVarUint();
        if ( poseCount > kMaxDriveTargets )
            return ReadResult::Invalid;
        uint32 previousGroupID = 0;
        for ( uint64 index = 0; index < poseCount && reader.hasFailed() == false; ++index )
        {
            FractureGroupPose pose;
            pose._groupID = reader.readVarUint<uint32>();
            pose._bGone   = reader.readBits( 1 ) != 0 ? SW_TRUE : SW_FALSE;
            if ( reader.hasFailed() == false && pose._groupID <= previousGroupID )
            {
                outListPose.clear();
                return ReadResult::Invalid;
            }
            previousGroupID = pose._groupID;
            if ( pose._bGone == SW_FALSE )
            {
                // 유한하지 않은 값은 읽기가 넘침으로 표시한다 — 아래에서 자세가 잘린 것으로 거절된다.
                pose._position     = reader.readFiniteFloat3();
                pose._rotation._x  = reader.readFiniteFloat();
                pose._rotation._y  = reader.readFiniteFloat();
                pose._rotation._z  = reader.readFiniteFloat();
                pose._rotation._w  = reader.readFiniteFloat();
                const bool bFinite = reader.hasFailed() == false;
                if ( bFinite == false )
                    break;
                if ( pose._rotation.isNormalized( MathUtil::kCoarseEpsilon ) == false )
                {
                    outListPose.clear();
                    return ReadResult::Invalid;
                }
            }
            outListPose.push_back( pose );
        }
        if ( reader.hasFailed() )
        {
            outListPose.clear();
            return ReadResult::Invalid;
        }
        return ReadResult::Read;
    }
} // namespace sw
