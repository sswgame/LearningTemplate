#include "pch.h"

#include "Engine/Base/FormatDesc.h"

#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/fixed_string.h"

namespace sw
{
    namespace
    {
        static_assert( FormatDesc{ "SWPK" }._tag == ByteOrderCodec::makeFourCC( "SWPK" ), "a format tag is the FourCC of its letters" );
        static_assert( std::is_constructible_v<FormatDesc, const utf8 ( & )[5], uint32>, "derived data raises its version by number" );
        static_assert( std::is_constructible_v<StateFormatDesc, const utf8 ( & )[5], uint32> == false, "a state format version is its upgrade step count, never a number" );
    } // namespace

    void FormatDesc::write( vector<uint8>& outBytes ) const
    {
        ByteOrderCodec::appendUint32( outBytes, _tag );
        ByteOrderCodec::appendUint32( outBytes, _version );
    }

    void FormatDesc::write( BitWriter& outWriter ) const
    {
        outWriter.writeUint32( _tag );
        outWriter.writeVarUint( _version );
    }

    expected<void> FormatDesc::check( ByteReader& reader, size_t headBytes ) const
    {
        const bool   bShort  = reader.getRemainingByteCount() < headBytes;
        const uint32 tag     = reader.readUint32();
        const uint32 version = reader.readUint32();
        if ( bShort || reader.hasFailed() )
            return unexpected( Error{ ErrorType::InvalidArgument, kHeadCutReason } );
        return check( tag, version );
    }

    expected<void> FormatDesc::check( BitReader& reader ) const
    {
        const uint32 tag     = reader.readUint32();
        const uint32 version = reader.readVarUint<uint32>();
        if ( reader.hasFailed() )
            return unexpected( Error{ ErrorType::InvalidArgument, kHeadCutReason } );
        return check( tag, version );
    }

    expected<void> FormatDesc::check( uint32 tag, uint32 version ) const
    {
        if ( tag != _tag )
            return unexpected( Error{ ErrorType::InvalidArgument, "the bytes are another format - expected", makeTagText().view() } );
        if ( version == _version )
            return {};
        StringBuilder<constant::buffer::kMax64> detail;
        detail.appendFormat( "%# version %#, this build reads %#", makeTagText(), version, _version );
        return unexpected( Error{ ErrorType::Unsupported, version > _version ? "the bytes were written by a newer build" : "the bytes are an older version - write them again", detail.view() } );
    }

    bool FormatDesc::readVersion( BitReader& reader ) const
    {
        const uint32 version = reader.readVarUint<uint32>();
        return reader.hasFailed() == false && version == _version;
    }

    bool FormatDesc::report( const expected<void>& checked, string_view sourceName )
    {
        if ( checked.has_value() == false )
            SW_LOG_ERROR_ID( "Format.HeadRefused", "'%#' is not read: %#", sourceName, checked.error() );
        return checked.has_value();
    }

    void FormatDesc::reportCannotUpgrade( string_view type, uint32 fromVersion, uint32 toVersion )
    {
        if ( fromVersion > toVersion )
            SW_LOG_ERROR_ID( "FormatUpgrade.NewerThanSupported", "%# format version %# is newer than the supported %# - written by a newer build", type, fromVersion, toVersion );
        else
            SW_LOG_ERROR_ID( "FormatUpgrade.StepMissing", "%# format version %# has no upgrade step towards %# - add the step or rewrite the data", type, fromVersion, toVersion );
    }

    fixed_string<constant::buffer::kMax16> FormatDesc::makeTagText() const
    {
        const utf8                             arrLetter[] = { static_cast<utf8>( _tag & 0xFFu ), static_cast<utf8>( ( _tag >> 8 ) & 0xFFu ), static_cast<utf8>( ( _tag >> 16 ) & 0xFFu ),
                                                               static_cast<utf8>( ( _tag >> 24 ) & 0xFFu ) };
        fixed_string<constant::buffer::kMax16> text;
        text = string_view{ arrLetter, sizeof( arrLetter ) };
        return text;
    }
} // namespace sw
