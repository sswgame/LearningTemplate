#include "pch.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "Core/Base/Duration.h"
#include "Core/Log/Logger.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/FixedStepTimer.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Behavior/FlagRegistry.h"
#include "Engine/Serialization/Format/FormatUpgradeStep.h"

namespace sw
{
    void StateIO::value( hashed_string& inoutName )
    {
        if ( isReading() )
        {
            (void)readName( *_pArchive, inoutName ); // 실패는 아카이브 오류에 남는다
            return;
        }
        writeName( *_pArchive, inoutName );
    }

    void StateIO::value( TagID& inoutTag )
    {
        declaredName( inoutTag );
    }

    void StateIO::value( FlagName& inoutFlag )
    {
        declaredName( inoutFlag );
    }

    void StateIO::rejectUndeclaredName( const hashed_string& name )
    {
        SW_LOG_ERROR_ID( "StateIO.UndeclaredName", "state names '%#', which no declaration table (<pack>/data/tags.xml, flags.xml) declares - the state is not read", name.c_str() );
        fail();
    }

    void StateIO::value( string& inoutText )
    {
        if ( isReading() )
        {
            *_pArchive >> inoutText;
            return;
        }
        *_pArchive << string_view( inoutText );
    }

    void StateIO::value( int2& inoutValue )
    {
        if ( isReading() )
        {
            readInt2( *_pArchive, inoutValue );
            return;
        }
        writeInt2( *_pArchive, inoutValue );
    }

    void StateIO::value( Radians& inoutValue )
    {
        float32 radians = inoutValue.radians();
        value( radians );
        if ( isReading() )
            inoutValue = Radians::fromRadians( radians );
    }

    void StateIO::value( Duration& inoutValue )
    {
        int64 nanoseconds = inoutValue.toNanoseconds();
        value( nanoseconds );
        if ( isReading() )
            inoutValue = Duration::fromNanoseconds( nanoseconds );
    }

    void StateIO::value( Countdown& inoutCountdown )
    {
        if ( isReading() )
        {
            check( readCountdown( *_pArchive, inoutCountdown ) );
            return;
        }
        writeCountdown( *_pArchive, inoutCountdown );
    }

    void StateIO::value( FixedStepTimer& inoutTimer )
    {
        if ( isReading() )
        {
            check( readStepTimer( *_pArchive, inoutTimer ) );
            return;
        }
        writeStepTimer( *_pArchive, inoutTimer );
    }

    void StateIO::value( RateAccumulator& inoutAccumulator )
    {
        if ( isReading() )
        {
            check( readRateAccumulator( *_pArchive, inoutAccumulator ) );
            return;
        }
        writeRateAccumulator( *_pArchive, inoutAccumulator );
    }

    void StateIO::valueRandom( DeterministicRandom32& inoutRandom )
    {
        if ( isReading() )
        {
            check( readRandom( *_pArchive, inoutRandom ) );
            return;
        }
        writeRandom( *_pArchive, inoutRandom );
    }

    void StateIO::writeStateValue( const StateValueFunction pStateValue, const void* pValue, vector<uint8>& outBytes )
    {
        Archive bytes;
        {
            StateIO io( bytes );
            pStateValue( io, const_cast<void*>( pValue ) );
        }
        outBytes.insert( outBytes.end(), bytes.getData(), bytes.getData() + bytes.getSize() );
    }

    bool StateIO::readStateValue( const StateValueFunction pStateValue, void* pValue, const uint8* pData, const size_t size )
    {
        Archive bytes( pData, static_cast<uint64>( size ) );
        bool    bRead = false;
        {
            StateIO io( bytes );
            pStateValue( io, pValue );
            bRead = io.isOk();
        } // 판을 올려 읽었으면 남은 바이트가 이때 돌아온다
        return bRead && bytes.isOk() && bytes.getRemainingBytes() == 0;
    }

    StateIO::~StateIO()
    {
        if ( _pUpgradedArchive == nullptr )
            return;
        if ( _pUpgradedArchive->isError() )
        {
            _pSourceArchive->setError();
            return;
        }
        // 단계는 머리 뒤 남은 꼬리를 그대로 옮긴다 — 읽지 않고 남은 바이트는 원래 아카이브의 같은 꼬리다.
        (void)_pSourceArchive->setOffset( _pSourceArchive->getSize() - _pUpgradedArchive->getRemainingBytes() );
    }

    void StateIO::reportNotReverted( const utf8* pTypeName )
    {
        SW_LOG_ERROR_ID( "StateIO.StateNotReverted", "%#: a refused state was read halfway and the state before it cannot be read back", pTypeName );
    }

    void StateIO::header( const FormatDesc& format )
    {
        if ( isWriting() )
        {
            _pArchive->writeFormatHead( format );
            return;
        }
        uint32 readTag     = 0;
        uint32 readVersion = 0;
        *_pArchive >> readTag;
        *_pArchive >> readVersion;
        if ( check( _pArchive->isOk() ) == false )
            return;
        if ( readTag != format._tag )
        {
            SW_LOG_WARNING_ID( "StateIO.HeaderTagMismatch", "State header tag %# is not the expected %# - the bytes are another format, so its version cannot be known and it is refused (no upgrade)", readTag, format._tag );
            fail();
            return;
        }
        if ( readVersion == format._version )
            return;
        // 옛 판 — 머리 뒤 바이트를 사슬로 올리고 그 바이트에서 이어 읽는다. 한 입구에서 두 번 올리는 일은 없다(안쪽 형식의 머리는 올린 바이트 안에서 다시 올린다).
        vector<uint8> bytes;
        readRemainingBytes( *_pArchive, bytes );
        if ( check( FormatUpgradeStep::raise( format, readVersion, bytes ) ) == false )
            return;
        unique_ptr<Archive> pUpgraded = make_unique<Archive>();
        pUpgraded->writeBytes( bytes.data(), bytes.size() );
        pUpgraded->setReadModeAndResetPosition( true );
        _pUpgradedArchive = std::move( pUpgraded ); // 안쪽 형식이 올린 바이트 안에서 또 올렸으면 앞 버퍼는 이미 다 옮겼다
        _pArchive         = _pUpgradedArchive.get();
    }

    void StateIO::readRemainingBytes( Archive& archive, vector<uint8>& outBytes )
    {
        const uint64 remaining = archive.getRemainingBytes();
        outBytes.clear();
        if ( remaining == 0 )
            return;
        const uint8* pBytes = archive.readBytesView( remaining );
        if ( pBytes != nullptr )
            outBytes.assign( pBytes, pBytes + remaining );
    }

    void StateIO::writeSectionTableHeader( Archive& outArchive, const FormatDesc& format, uint32 sectionCount )
    {
        outArchive.writeFormatHead( format );
        outArchive << sectionCount;
    }

    void StateIO::warnBrokenSection( const utf8* pName )
    {
        SW_LOG_WARNING_ID( "StateIO.SectionTableSectionBroken", "StateIO: %# section is broken", pName );
    }

    void StateIO::warnUnknownSection( uint32 tag )
    {
        SW_LOG_WARNING_ID( "StateIO.SectionTableUnknownSkipped", "StateIO: unknown section %# skipped", tag );
    }

    void StateIO::rejectSectionTable( StateIO& io, const utf8* pOwnerName )
    {
        SW_LOG_ERROR_ID( "StateIO.SectionTableLoadRejected", "StateIO: a section of the save could not be read - the save is not loaded (%# is unchanged)", pOwnerName );
        io.fail();
    }

    bool StateIO::upgradeSectionBody( const FormatDesc& format, uint32 fromVersion, Archive& inoutBody )
    {
        if ( fromVersion == format._version )
            return true;
        vector<uint8> bytes;
        Archive       body = inoutBody.createReadView(); // 실패하면 받은 본문을 그대로 둔다
        readRemainingBytes( body, bytes );
        if ( FormatUpgradeStep::raise( format, fromVersion, bytes ) == false )
            return false;
        Archive upgraded;
        upgraded.writeBytes( bytes.data(), bytes.size() );
        upgraded.setReadModeAndResetPosition( true );
        inoutBody = std::move( upgraded );
        return true;
    }

    void StateIO::count( uint32 minBytesPerElement, uint32& inoutCount )
    {
        const uint32 count = listCount( minBytesPerElement, inoutCount );
        if ( isReading() && _pArchive->isOk() )
            inoutCount = count; // 실패는 아카이브 오류에 남고 칸은 건드리지 않는다
    }

    uint32 StateIO::listCount( uint32 minBytesPerElement, size_t writtenCount )
    {
        if ( isReading() )
        {
            const uint32 count = _pArchive->readCount( minBytesPerElement ); // 개수 거르기는 `ReadLimits::canHoldCount` 한 곳이다
            return _pArchive->isOk() ? count : 0u;
        }
        // 목록 크기를 잘라 쓰면 개수와 뒤에 쓴 원소가 어긋나 읽는 쪽이 원소를 개수로 읽는다.
        const optional<uint32> count = narrowLength<uint32>( writtenCount );
        if ( count.has_value() == false )
        {
            _pArchive->setError();
            return 0;
        }
        *_pArchive << *count;
        return *count;
    }

    void StateIO::writeSection( Archive& outArchive, const FormatDesc& format, const Archive& body )
    {
        outArchive.writeFormatHead( format );
        outArchive.writeSection( body.getData(), body.getSize() );
    }

    optional<StateIO::Section> StateIO::readSection( Archive& archive )
    {
        Section section;
        uint32  bodySize = 0;
        archive >> section._tag;
        archive >> section._version;
        archive >> bodySize;
        if ( archive.isError() || archive.hasBytesAvailable( bodySize ) == false )
        {
            archive.setError();
            return nullopt;
        }
        section._body = archive.readSubArchive( bodySize );
        if ( section._body.isOk() == false )
            return nullopt;
        return section;
    }

    bool StateIO::readExpectedSection( Archive& archive, const FormatDesc& format, Archive& outBody )
    {
        optional<Section> section = readSection( archive );
        if ( section.has_value() == false || section->_tag != format._tag )
            return false;
        outBody = std::move( section->_body );
        return upgradeSectionBody( format, section->_version, outBody );
    }

    void StateIO::writeName( Archive& outArchive, const hashed_string& name )
    {
        // 빈 이름은 빈 글로 쓴다(`view()` 는 빈 이름이면 빈 글이다 — "None" 을 쓰면 읽을 때 "None" 이라는 이름으로 볼 쪽이 생긴다).
        outArchive << name.view();
    }

    bool StateIO::readName( Archive& archive, hashed_string& outName )
    {
        string text;
        archive >> text;
        if ( archive.isError() )
            return false;
        outName = text.empty() ? hashed_string{} : hashed_string( text );
        return true;
    }

    namespace
    {
        template <typename TID>
        void writeIDListImpl( Archive& outArchive, const vector<TID>& listID )
        {
            const optional<uint32> count = narrowLength<uint32>( listID.size() );
            if ( count.has_value() == false )
            {
                outArchive.setError();
                return;
            }
            outArchive << *count;
            for ( const TID id : listID )
            {
                outArchive << id;
            }
        }

        template <typename TID>
        [[nodiscard]] bool readIDListImpl( Archive& archive, vector<TID>& outListID )
        {
            const uint32 count = archive.readCount( sizeof( TID ) );
            if ( archive.isError() )
                return false;
            outListID.resize( count );
            for ( TID& id : outListID )
            {
                archive >> id;
            }
            return archive.isOk();
        }
    } // namespace

    void StateIO::writeIDList( Archive& outArchive, const vector<uint32>& listID )
    {
        writeIDListImpl( outArchive, listID );
    }
    bool StateIO::readIDList( Archive& archive, vector<uint32>& outListID )
    {
        return readIDListImpl( archive, outListID );
    }
    void StateIO::writeIDList( Archive& outArchive, const vector<uint64>& listID )
    {
        writeIDListImpl( outArchive, listID );
    }
    bool StateIO::readIDList( Archive& archive, vector<uint64>& outListID )
    {
        return readIDListImpl( archive, outListID );
    }

    void StateIO::writeInt2( Archive& outArchive, const int2& value )
    {
        outArchive << value._x;
        outArchive << value._y;
    }

    void StateIO::readInt2( Archive& archive, int2& outValue )
    {
        archive >> outValue._x;
        archive >> outValue._y;
    }

    void StateIO::writeRandom( Archive& outArchive, const DeterministicRandom32& random )
    {
        outArchive << random.getState();
    }

    bool StateIO::readRandom( Archive& archive, DeterministicRandom32& outRandom )
    {
        uint32 state = 0;
        archive >> state;
        if ( archive.isError() || state == 0 )
            return false;
        outRandom.setSeed( state ); // 상태는 0 이 아니다 — 씨앗으로 다시 두면 같은 수열이 이어진다
        return true;
    }

    void StateIO::writeStepTimer( Archive& outArchive, const FixedStepTimer& timer )
    {
        outArchive << timer.getAccumulator();
    }

    bool StateIO::readStepTimer( Archive& archive, FixedStepTimer& inoutTimer )
    {
        float32 accumulator = 0.0f;
        archive >> accumulator;
        return archive.isError() == false && inoutTimer.restoreAccumulator( accumulator );
    }

    void StateIO::writeCountdown( Archive& outArchive, const Countdown& countdown )
    {
        outArchive << countdown._remaining;
    }

    bool StateIO::readCountdown( Archive& archive, Countdown& outCountdown )
    {
        float32 remaining = 0.0f;
        archive >> remaining;
        // NaN 은 자기 자신과 같지 않다
        if ( archive.isError() || ( remaining == remaining ) == false )
            return false;
        outCountdown._remaining = remaining;
        return true;
    }

    void StateIO::writeRateAccumulator( Archive& outArchive, const RateAccumulator& accumulator )
    {
        outArchive << accumulator._fraction;
    }

    bool StateIO::readRateAccumulator( Archive& archive, RateAccumulator& outAccumulator )
    {
        float32 fraction = 0.0f;
        archive >> fraction;
        // 정수가 된 몫은 그때그때 빼 간다. 터무니없는 값은 `takeOne` 고리가 끝나지 않는다(1e30 - 1 == 1e30). NaN 은 비교가 모두 거짓이라 범위 안쪽 비교로 거른다.
        if ( archive.isError() || ( 0.0f <= fraction && fraction < 1.0f ) == false )
            return false;
        outAccumulator._fraction = fraction;
        return true;
    }
} // namespace sw
