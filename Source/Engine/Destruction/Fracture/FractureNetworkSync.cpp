#include "pch.h"

#include "Engine/Destruction/Fracture/FractureNetworkSync.h"

#include "Core/Serialization/BitWriter.h"

namespace sw
{
    FractureNetworkSync::FractureNetworkSync()
        : _driveMutex{}
        , _listPendingDrive{}
        , _listRecentHash{}
    {
    }

    void FractureNetworkSync::recordStateHash( uint32 eventCount, uint64 hash )
    {
        // 받는 쪽 컴포넌트만 처음 기록할 때 슬롯을 잡는다. 권한 쪽이나 파괴를 받지 않는 컴포넌트는 슬롯을 갖지 않는다.
        if ( _listRecentHash.getCapacity() != static_cast<int32>( kRecentHashCount ) )
            _listRecentHash.initialize( static_cast<int32>( kRecentHashCount ) );
        _listRecentHash.acquire( eventCount ) = hash;
    }

    bool FractureNetworkSync::findStateHash( uint32 eventCount, uint64& outHash ) const
    {
        const uint64* pHash = _listRecentHash.find( eventCount );
        if ( pHash == nullptr )
            return false;
        outHash = *pHash;
        return true;
    }

    void FractureNetworkSync::queueDriveTarget( const FractureGroupPose& target )
    {
        ScopedLock<mutex> lock{ _driveMutex };
        for ( FractureGroupPose& existing : _listPendingDrive )
        {
            if ( existing._groupID == target._groupID )
            {
                existing = target;
                return;
            }
        }
        _listPendingDrive.push_back( target );
    }

    void FractureNetworkSync::takeDriveTargets( vector<FractureGroupPose>& outListTarget )
    {
        outListTarget.clear();
        ScopedLock<mutex> lock{ _driveMutex };
        outListTarget.swap( _listPendingDrive );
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
            writer.writeFloat( pose._position._x );
            writer.writeFloat( pose._position._y );
            writer.writeFloat( pose._position._z );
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
        BitReader reader( bytes.data(), static_cast<int32>( bytes.size() ) );
        if ( kFormat.check( reader ).has_value() == false )
            return ReadResult::Invalid;
        // 상태 바이트의 상한은 남은 바이트다. 받은 스냅샷 자체가 길이를 정한다(조각은 이미 모아 왔다).
        if ( reader.readBlob( outStateBytes, reader.getBitsRemaining() / 8 ) == false || outStateBytes.empty() )
        {
            outStateBytes.clear();
            return ReadResult::Invalid;
        }
        const uint64 poseCount = reader.readVarUint();
        for ( uint64 index = 0; index < poseCount && reader.hasOverflowed() == false; ++index )
        {
            FractureGroupPose pose;
            pose._groupID = reader.readVarUint<uint32>();
            pose._bGone   = reader.readBits( 1 ) != 0 ? SW_TRUE : SW_FALSE;
            if ( pose._bGone == SW_FALSE )
            {
                // 유한하지 않은 값은 읽기가 넘침으로 표시한다 — 아래에서 자세가 잘린 것으로 거절된다.
                pose._position._x  = reader.readFiniteFloat();
                pose._position._y  = reader.readFiniteFloat();
                pose._position._z  = reader.readFiniteFloat();
                pose._rotation._x  = reader.readFiniteFloat();
                pose._rotation._y  = reader.readFiniteFloat();
                pose._rotation._z  = reader.readFiniteFloat();
                pose._rotation._w  = reader.readFiniteFloat();
                const bool bFinite = reader.hasOverflowed() == false;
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
        if ( reader.hasOverflowed() )
        {
            outListPose.clear();
            return ReadResult::Invalid;
        }
        return ReadResult::Read;
    }
} // namespace sw
