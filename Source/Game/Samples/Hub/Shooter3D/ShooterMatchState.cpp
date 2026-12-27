#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterMatchState.h"

#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"

namespace sw
{
    void ShooterMatchState::encode( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        ByteWriter writer( outBytes );
        writer.writeUint8( kVersion );
        writer.writeUint32( static_cast<uint32>( _listSeat.size() ) );
        for ( const ShooterMatchPlayerSlot& seat : _listSeat )
        {
            writer.writeUint64( seat._accountID );
            writer.writeUint64( seat._matchID );
            writer.writeUint32( seat._killCount );
            writer.writeUint32( static_cast<uint32>( seat._downCount ) );
            writer.writeFloat32( seat._health );
            writer.writeFloat3( seat._feet );
            writer.writeUint8( seat._bScoreReported );
            writer.writeUint8( seat._bOut );
        }
    }

    bool ShooterMatchState::decode( const vector<uint8>& bytes, uint32 maxSeatCount )
    {
        _listSeat.clear();
        ByteReader   reader( bytes.data(), bytes.size() );
        const uint8  version   = reader.readUint8();
        const uint32 seatCount = reader.readUint32();
        const bool   bHeader   = reader.hasFailed() == false && version == kVersion && seatCount <= maxSeatCount;
        if ( bHeader == false )
            return false;
        for ( uint32 index = 0; index < seatCount; ++index )
        {
            ShooterMatchPlayerSlot& seat = _listSeat.emplace_back();
            seat._accountID              = reader.readUint64();
            seat._matchID                = reader.readUint64();
            seat._killCount              = reader.readUint32();
            seat._downCount              = static_cast<int32>( reader.readUint32() );
            seat._health                 = reader.readFloat32();
            seat._feet                   = reader.readFloat3();
            seat._bScoreReported         = reader.readUint8() != 0 ? SW_TRUE : SW_FALSE;
            seat._bOut                   = reader.readUint8() != 0 ? SW_TRUE : SW_FALSE;
            const bool bFeetFinite       = MathUtil::isFinite( seat._feet._x ) && MathUtil::isFinite( seat._feet._y ) && MathUtil::isFinite( seat._feet._z );
            const bool bValid            = bFeetFinite && MathUtil::isFinite( seat._health ) && seat._downCount >= 0;
            if ( bValid == false )
                break;
        }
        const bool bComplete = reader.hasFailed() == false && _listSeat.size() == seatCount && reader.getRemainingByteCount() == 0;
        if ( bComplete == false )
            _listSeat.clear();
        return bComplete;
    }
} // namespace sw
