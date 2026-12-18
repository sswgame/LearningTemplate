#include "pch.h"

#include "Engine/Asset/Cook/CookRecord.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Process/Process.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/ContentHash.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct CookRecordInternal
        {
            /** @brief 16 자리 hex 를 읽습니다. 형식이 아니면 false 입니다. */
            [[nodiscard]] static bool parseHex( string_view text, uint64& outValue )
            {
                return text.size() == CharUtil::kMaxHexDigitCount && CharUtil::tryParseHexFixed( text, outValue );
            }

            /** @brief 찾지 못한 입력의 해시 칸입니다. 해시 칸과 폭이 같아 줄 모양이 하나다(`0000000000000000` 은 해시 0 이라 이 자리에 쓰지 않는다). */
            static constexpr string_view kMissingHashText{ "----------------" };
            static_assert( kMissingHashText.size() == CharUtil::kMaxHexDigitCount, "the missing mark keeps the hash column width" );

            /** @brief 입력 줄의 해시 칸(16 자리 hex 또는 `kMissingHashText`)을 읽습니다. 형식이 아니면 false 입니다. */
            [[nodiscard]] static bool parseInputHash( string_view text, optional<uint64>& outHash )
            {
                if ( text == kMissingHashText )
                {
                    outHash = nullopt;
                    return true;
                }
                uint64 hash = 0;
                if ( parseHex( text, hash ) == false )
                    return false;
                outHash = hash;
                return true;
            }

            /** @brief DDC 항목 머리 크기입니다: "<`DerivedDataCache::kEntryHeader`> <서술 길이 hex16> <본문 해시 hex16>\n" — 고정 폭이라 서술 앞까지 글자 수가 정해져 있다. */
            static constexpr size_t kEntryHeaderSize = DerivedDataCache::kEntryHeader.size() + 1 + CharUtil::kMaxHexDigitCount + 1 + CharUtil::kMaxHexDigitCount + 1;

            /** @brief 항목의 본문 앞부분(머리 + 키 서술)입니다. */
            static string makeEntryHead( string_view keyDescription, uint64 payloadHash )
            {
                string head( DerivedDataCache::kEntryHeader );
                head.append( " " ).append( HexUtil::encodeUint64( keyDescription.size() ) ).append( " " ).append( HexUtil::encodeUint64( payloadHash ) );
                head.push_back( '\n' );
                head.append( keyDescription );
                return head;
            }

            /**
             * @brief 항목 @p path 를 검증하며 본문을 조각(`ContentHash::kStreamChunkBytes`)으로 @p sink( pData, size ) 에 넘깁니다 — 항목을 한 벡터로 들지 않는다(큰 쿠킹 출력).
             * @details 본문 해시는 다 흘린 뒤에야 안다 — Valid 가 아니면 부르는 쪽이 받은 조각을 버린다(파일 출력은 `AtomicFileWriter` 를 커밋하지 않는다).
             *          @p sink 가 false 면 Unreadable 로 멈춘다. @p outPayloadHash 는 머리에 적힌 본문 해시다. 로그를 남기지 않는다.
             */
            template <typename SinkFn>
            [[nodiscard]] static DerivedDataEntryState scanEntry( const AbsolutePath& path, string_view keyDescription, SinkFn&& sink, uint64& outPayloadHash )
            {
                outPayloadHash = 0;
                FileStat entryStat{};
                if ( FileUtil::getFileStat( path, entryStat ) == false )
                    return DerivedDataEntryState::Missing;
                const uint64  fileSize = entryStat._sizeBytes;
                const size_t  headSize = kEntryHeaderSize + keyDescription.size();
                vector<uint8> chunk;
                if ( FileUtil::readFile( path, chunk, ByteRange{ 0, MathUtil::min( uint64{ headSize }, fileSize ) } ).has_value() == false ) // 짧은 파일은 아래 머리 판정이 거른다
                    return DerivedDataEntryState::Unreadable;
                const string_view text{ reinterpret_cast<const char*>( chunk.data() ), chunk.size() };
                const string_view header          = DerivedDataCache::kEntryHeader;
                uint64            descriptionSize = 0;
                const bool        bHeaderValid    = text.size() >= kEntryHeaderSize && text.substr( 0, header.size() ) == header && text[kEntryHeaderSize - 1] == '\n' &&
                                          parseHex( text.substr( header.size() + 1, CharUtil::kMaxHexDigitCount ), descriptionSize ) &&
                                          parseHex( text.substr( kEntryHeaderSize - 1 - CharUtil::kMaxHexDigitCount, CharUtil::kMaxHexDigitCount ), outPayloadHash );
                if ( bHeaderValid == false )
                    return DerivedDataEntryState::InvalidFormat;
                if ( descriptionSize != keyDescription.size() )
                    return DerivedDataEntryState::KeyCollision;
                if ( text.size() < headSize )
                    return DerivedDataEntryState::InvalidFormat; // 서술 중간에서 잘린 파일
                if ( text.substr( kEntryHeaderSize ) != keyDescription )
                    return DerivedDataEntryState::KeyCollision;
                uint64 state = ContentHash::kInitialState;
                for ( uint64 offset = headSize; offset < fileSize; offset += chunk.size() )
                {
                    if ( FileUtil::readFile( path, chunk, ByteRange{ offset, MathUtil::min( ContentHash::kStreamChunkBytes, fileSize - offset ) } ).has_value() == false )
                        return DerivedDataEntryState::Unreadable;
                    state = ContentHash::appendBytes( state, chunk.data(), chunk.size() );
                    if ( sink( chunk.data(), chunk.size() ) == false )
                        return DerivedDataEntryState::Unreadable;
                }
                return state == outPayloadHash ? DerivedDataEntryState::Valid : DerivedDataEntryState::PayloadCorrupt;
            }

            /** @brief 찾기에서 본 항목 상태를 알립니다 — 없으면 조용히, 그 밖의 미스는 이유를 남깁니다. Valid 면 true 입니다. */
            [[nodiscard]] static bool reportEntry( const AbsolutePath& path, DerivedDataEntryState state )
            {
                switch ( state )
                {
                    case DerivedDataEntryState::Valid:
                    {
                        return true;
                    }
                    case DerivedDataEntryState::Missing:
                    {
                        return false;
                    }
                    case DerivedDataEntryState::Unreadable:
                    {
                        SW_LOG_WARNING_ID( "DDC.EntryUnreadable", "DDC entry '%#' cannot be read - treated as a miss", path.str() );
                        return false;
                    }
                    case DerivedDataEntryState::InvalidFormat:
                    {
                        // 옛 형식 항목(형식을 올린 뒤 한 번)이 대부분이라 정보 로그다 — 다시 구우면 새 형식으로 덮인다.
                        SW_LOG_INFO_ID( "DDC.EntryInvalid", "DDC entry '%#' is not a '%#' entry - treated as a miss", path.str(), DerivedDataCache::kEntryHeader );
                        return false;
                    }
                    case DerivedDataEntryState::KeyCollision:
                    {
                        SW_LOG_WARNING_ID( "DDC.KeyCollision", "DDC entry '%#' was written for another job with the same key - treated as a miss", path.str() );
                        return false;
                    }
                    case DerivedDataEntryState::PayloadCorrupt:
                    {
                        SW_LOG_WARNING_ID( "DDC.PayloadCorrupt", "DDC entry '%#' does not match its payload hash - treated as a miss", path.str() );
                        return false;
                    }
                }
                return false;
            }

            /** @brief 쓰기 가능 층에서 히트한 항목의 쓰기 시각을 지금으로 올립니다(언리얼 파일 DDC 의 touch). `clean-dev-caches` 가 이 시각을 마지막 사용으로 보고 오래된 것부터 지운다. 하루 안에 올린 항목은 건너뛴다(히트마다 메타데이터를 쓰지 않게). */
            static void touchEntry( const DerivedDataLayer& layer, const AbsolutePath& path )
            {
                constexpr int64 kTouchIntervalTicks = constant::time::kSecondsPerDay * FileUtil::kFileTimeTicksPerSecond;
                const int64     now                 = FileUtil::getCurrentFileWriteTime();
                FileStat        entryStat{};
                const bool      bStatRead = layer._access == DerivedDataAccess::ReadWrite && FileUtil::getFileStat( path, entryStat, FileStatTarget::FileOrFolder );
                if ( bStatRead && now - static_cast<int64>( entryStat._writeTime ) > kTouchIntervalTicks )
                    (void)FileUtil::setFileWriteTime( path, now ); // 실패는 setFileWriteTime 이 알린다. 히트를 무르지 않는다(다음 정리에 일찍 지워질 뿐)
            }

            /** @brief 파일 @p sourcePath 를 조각으로 @p writer 끝에 붙입니다(한 벡터로 들지 않는다). */
            [[nodiscard]] static bool appendFile( AtomicFileWriter& writer, const AbsolutePath& sourcePath )
            {
                FileStat sourceStat{};
                if ( FileUtil::getFileStat( sourcePath, sourceStat ) == false )
                    return false;
                vector<uint8> chunk;
                for ( uint64 offset = 0; offset < sourceStat._sizeBytes; offset += chunk.size() )
                {
                    if ( FileUtil::readFile( sourcePath, chunk, ByteRange{ offset, MathUtil::min( ContentHash::kStreamChunkBytes, sourceStat._sizeBytes - offset ) } ).has_value() == false ||
                         writer.append( chunk.data(), chunk.size() ).has_value() == false )
                        return false;
                }
                return true;
            }

            /**
             * @brief 항목 파일 @p path 를 씁니다 — 머리 + 서술 뒤에 @p appendPayload( writer ) 가 본문을 붙인다. 같은 서술 · 같은 본문이 이미 있으면 쓰지 않고 true 입니다.
             * @details 쓰기는 임시 파일 + 원자 교체(`AtomicFileWriter`)다(반쯤 쓴 항목을 읽는 쪽이 보지 않는다). 교체에 졌으면(다른 프로세스 · 스레드가 같은 자리를 막 바꿨다) 그 자리가 같은 항목인지 본다.
             *          로그 없는 커밋(`FileFailureLog::Quiet`)을 쓴다 — 교체에 진 것(`ErrorKind::Conflict`)은 경쟁의 정상 결과라 오류 로그를 남기면 그 실행의 테스트가 "예상하지 않은 Error" 로 진다.
             *          같은 항목인지는 본문까지 본다 — 결정적이지 않은 생산자의 새 바이트는 덮어써야 기록과 맞는다.
             */
            template <typename AppendPayloadFn>
            [[nodiscard]] static bool writeEntry( const AbsolutePath& path, string_view keyDescription, uint64 payloadHash, AppendPayloadFn&& appendPayload )
            {
                const auto isSameEntry = [&]()
                {
                    uint64 existingHash = 0;
                    return scanEntry( path, keyDescription, []( const uint8*, size_t )
                    { return true; }, existingHash ) == DerivedDataEntryState::Valid &&
                           existingHash == payloadHash;
                };
                if ( isSameEntry() )
                    return true;
                const string     head = makeEntryHead( keyDescription, payloadHash );
                AtomicFileWriter writer;
                const bool       bStaged = writer.open( path ).has_value() &&
                                     writer.append( reinterpret_cast<const uint8*>( head.data() ), head.size() ).has_value() && appendPayload( writer );
                const expected<void> committed       = bStaged ? writer.commit( FileFailureLog::Quiet )
                                                               : expected<void>{ unexpected( Error{ ErrorKind::ExternalFailure, "DDC entry was not staged", path.str() } ) };
                const bool           bLostRace       = committed.has_value() == false && committed.error().kind() == ErrorKind::Conflict;
                const bool           bOtherWroteSame = bLostRace && isSameEntry();
                if ( committed.has_value() || bOtherWroteSame )
                    return true;
                SW_LOG_WARNING_ID( "DDC.EntryNotWritten", "DDC entry '%#' could not be written (%#) - the next run cooks or imports it again", path.str(),
                                   bLostRace ? "replace lost to a different entry" : "refused or write failed" );
                return false;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    CookRecord CookRecord::make( const CookJob& job, uint64 outputHash )
    {
        CookRecord record;
        record._key        = job.computeKey();
        record._outputHash = outputHash;
        record._listInput  = job.getInputs();
        return record;
    }

    string CookRecord::makeHeader()
    {
        string header( kHeaderTag );
        header.push_back( ' ' );
        header.append( sw::to_string( kCookFormat._version ) );
        return header;
    }

    bool CookRecord::write( const AbsolutePath& absPath ) const
    {
        string text = makeHeader();
        text.append( "\nkey " ).append( HexUtil::encodeUint64( _key ) );
        text.append( "\noutput " ).append( HexUtil::encodeUint64( _outputHash ) );
        for ( const CookInput& input : _listInput )
        {
            const string hashColumn = input._contentHash.has_value() ? HexUtil::encodeUint64( *input._contentHash ) : string( CookRecordInternal::kMissingHashText );
            text.append( "\n" ).append( getEnumName( input._kind ) ).append( " " ).append( hashColumn ).append( " " );
            if ( input._kind == CookInputKind::Listing )
                text.append( input._extension ).append( " " );
            text.append( input._source );
        }
        text.append( "\n" );
        return FileUtil::writeFile( absPath, text ).has_value();
    }

    bool CookRecord::read( const AbsolutePath& absPath, CookRecord& outRecord )
    {
        outRecord = CookRecord{};
        string           text;
        const ReadResult read = FileUtil::readOptionalTextFile( absPath, text );
        if ( read == ReadResult::Missing )
            return false;
        if ( read == ReadResult::Invalid )
        {
            SW_LOG_WARNING_ID( "CookRecord.CookRecordCannotRead", "Cook record '%#' cannot be read - the job is cooked again", absPath.str() );
            return false;
        }
        vector<string_view> listLine;
        StringUtil::forEachLine( text, [&listLine]( string_view line )
        { listLine.push_back( line ); } );
        const string      currentHeader = makeHeader();
        const string_view header        = listLine.empty() ? string_view{} : StringUtil::trim( listLine[0] );
        if ( header != currentHeader )
        {
            // 다른 판의 기록은 깨진 것이 아니다 — 판을 올리면 모든 기록이 한 번 이 길로 와 조용히 다시 굽는다(경고면 그 실행의 시나리오가 진다).
            const bool bOtherVersion = header.size() > kHeaderTag.size() && StringUtil::startsWith( header, kHeaderTag ) && header[kHeaderTag.size()] == ' ';
            if ( bOtherVersion == false )
                SW_LOG_WARNING_ID( "Cook.RecordInvalid", "Cook record '%#' is not '%#' - the job is cooked again", absPath.str(), currentHeader );
            return false;
        }
        bool bHasKey    = false;
        bool bHasOutput = false;
        for ( size_t lineIndex = 1; lineIndex < listLine.size(); ++lineIndex )
        {
            const string_view line = StringUtil::trim( listLine[lineIndex] );
            if ( line.empty() )
                continue;
            const size_t                  firstSpace   = line.find( ' ' );
            const string_view             field        = line.substr( 0, firstSpace );
            const string_view             rest         = firstSpace == string_view::npos ? string_view{} : line.substr( firstSpace + 1 );
            bool                          bParsed      = false;
            const bool                    bHashed      = rest.size() > 17 && rest[16] == ' '; // 16 자리 해시, 빈칸, 나머지
            const string_view             afterHash    = bHashed ? rest.substr( 17 ) : string_view{};
            const size_t                  extensionEnd = afterHash.find( ' ' ); // 목록: 확장자, 빈칸, 폴더 id
            const bool                    bHasFolder   = extensionEnd != string_view::npos && extensionEnd + 1 < afterHash.size();
            const optional<CookInputKind> kind         = tryParseEnum<CookInputKind>( field ); // 입력 줄의 머리는 종류의 열거자 이름이다(옛 소문자 철자는 모르는 줄 — 다시 굽는다)
            const bool                    bHashedInput = kind.has_value() && *kind != CookInputKind::Listing && bHashed;
            if ( field == "key" )
            {
                bParsed = bHasKey = CookRecordInternal::parseHex( rest, outRecord._key );
            }
            else if ( field == "output" )
            {
                bParsed = bHasOutput = CookRecordInternal::parseHex( rest, outRecord._outputHash );
            }
            else if ( bHashedInput )
            {
                CookInput input;
                input._kind   = *kind;
                input._source = string( afterHash );
                bParsed       = CookRecordInternal::parseInputHash( rest.substr( 0, 16 ), input._contentHash );
                outRecord._listInput.push_back( std::move( input ) );
            }
            else if ( kind == CookInputKind::Listing && bHasFolder )
            {
                CookInput input;
                input._kind      = CookInputKind::Listing;
                input._extension = string( afterHash.substr( 0, extensionEnd ) );
                input._source    = string( afterHash.substr( extensionEnd + 1 ) );
                bParsed          = CookRecordInternal::parseInputHash( rest.substr( 0, 16 ), input._contentHash );
                outRecord._listInput.push_back( std::move( input ) );
            }
            if ( bParsed == false )
            {
                SW_LOG_WARNING_ID( "Cook.RecordInvalid", "Cook record '%#' line %# is malformed - the job is cooked again", absPath.str(), lineIndex + 1 );
                outRecord = CookRecord{};
                return false;
            }
        }
        if ( bHasKey == false || bHasOutput == false )
        {
            SW_LOG_WARNING_ID( "Cook.RecordInvalid", "Cook record '%#' has no key or output line - the job is cooked again", absPath.str() );
            outRecord = CookRecord{};
            return false;
        }
        return true;
    }

    bool CookRecord::isFresh( const CookJobDesc& desc ) const
    {
        return findChangedInput() == nullptr && isKeyCurrent( desc );
    }

    bool CookRecord::isKeyCurrent( const CookJobDesc& desc ) const
    {
        return CookJob::computeKey( desc, _listInput ) == _key;
    }

    const CookInput* CookRecord::findChangedInput() const
    {
        return VectorUtil::findIf( _listInput, [&]( const CookInput& input )
        {
            const expected<optional<uint64>> current = input.computeCurrentHash();
            return current.has_value() == false || *current != input._contentHash; // 읽지 못한 입력은 바뀐 것이다 — 다시 굽는 길이 읽기 실패를 알린다
        } );
    }

    void DerivedDataSettings::validate( ValidationContext& context ) const
    {
        if ( _listLayer.empty() )
        {
            context.addError( "DerivedDataSettings.Invalid", "the DDC config needs at least one layer" );
            return;
        }
        for ( const DerivedDataLayerSettings& entry : _listLayer )
        {
            // 폴더와 환경 변수 중 정확히 하나 — 둘 다 적으면 어느 쪽이 이기는지가 숨은 규칙이 된다.
            if ( entry._name.empty() || entry._root.empty() == entry._rootEnvironment.empty() )
            {
                context.addError( "DerivedDataSettings.Invalid", "a DDC layer needs a _name and exactly one of _root or _rootEnvironment (%#)", entry._name );
                return;
            }
        }
        return;
    }

    DerivedDataCache::DerivedDataCache( vector<DerivedDataLayer> listLayer )
        : _listLayer{ std::move( listLayer ) }
    {
    }

    expected<DerivedDataCache> DerivedDataCache::open( DerivedDataBucket bucket )
    {
        const string_view bucketName = getEnumName( bucket ); // 폴더 이름은 열거자 이름이다
        AbsolutePath      overrideRoot;
        if ( engine::isEveryEngineSubsystemBound() && engine::getSubsystem<CommandLine>().getArgument( CommandLineArgument::DDC_DIR, overrideRoot ) )
            return DerivedDataCache{ vector<DerivedDataLayer>{ DerivedDataLayer{ overrideRoot.join( bucketName ), DerivedDataAccess::ReadWrite } } };
        const expected<DerivedDataSettings> config = ConfigSubsystem::readConfig( DerivedDataSettings::kConfigFile );
        if ( config.has_value() == false )
            return unexpected( config.error() );
        vector<DerivedDataLayer> listLayer;
        for ( const DerivedDataLayerSettings& entry : config->_listLayer )
        {
            string environmentRoot;
            if ( entry._root.empty() && Process::tryReadEnvironmentNonEmpty( entry._rootEnvironment, environmentRoot ) == false )
            {
                SW_LOG_INFO_ID( "DDC.SharedLayerOff", "DDC layer '%#' is off - environment variable %# is not set", entry._name, entry._rootEnvironment );
                continue;
            }
            // 환경 변수는 머신마다 다른 절대 경로다 — 상대 글이면 toDiskPath 가 오류를 남기고 빈 경로라 그 층의 I/O 가 실패한다(폴백 없음).
            const AbsolutePath rootPath = entry._root.empty() ? FileUtil::toDiskPath( environmentRoot ) : ProcessRoots::get()._derivedData.join( entry._root );
            listLayer.push_back( DerivedDataLayer{ rootPath.join( bucketName ), entry._access } );
        }
        return DerivedDataCache{ std::move( listLayer ) };
    }

    AbsolutePath DerivedDataCache::makePath( size_t layerIndex, uint64 key ) const
    {
        const string hex = HexUtil::encodeUint64( key );
        return _listLayer[layerIndex]._rootPath.join( string_view( hex ).substr( 0, 2 ) ).join( hex );
    }

    AbsolutePath DerivedDataCache::makeRecordPath( size_t layerIndex, uint64 actionKey ) const
    {
        StringBuilder<constant::buffer::kMax64> name;
        const string                            hex = HexUtil::encodeUint64( actionKey );
        name.appendFormat( "%#.cookrec", hex );
        return _listLayer[layerIndex]._rootPath.join( string_view( hex ).substr( 0, 2 ) ).join( name.view() );
    }

    bool DerivedDataCache::readRecord( uint64 actionKey, CookRecord& outRecord ) const
    {
        for ( size_t layerIndex = 0; layerIndex < _listLayer.size(); ++layerIndex )
        {
            const AbsolutePath path = makeRecordPath( layerIndex, actionKey );
            if ( CookRecord::read( path, outRecord ) == false )
                continue;
            CookRecordInternal::touchEntry( _listLayer[layerIndex], path );
            return true;
        }
        return false;
    }

    bool DerivedDataCache::writeRecord( uint64 actionKey, const CookRecord& record ) const
    {
        bool bAllWritten = true;
        for ( size_t layerIndex = 0; layerIndex < _listLayer.size(); ++layerIndex )
        {
            if ( _listLayer[layerIndex]._access == DerivedDataAccess::ReadWrite )
                bAllWritten = record.write( makeRecordPath( layerIndex, actionKey ) ) && bAllWritten;
        }
        return bAllWritten;
    }

    bool DerivedDataCache::find( uint64 key, string_view keyDescription, vector<uint8>& outBytes ) const
    {
        for ( size_t layerIndex = 0; layerIndex < _listLayer.size(); ++layerIndex )
        {
            const AbsolutePath path        = makePath( layerIndex, key );
            uint64             payloadHash = 0; // 검증이 읽으며 구한 본문 해시라 채우기가 본문을 다시 해시하지 않는다
            if ( CookRecordInternal::reportEntry( path, validateEntry( path, keyDescription, outBytes, payloadHash ) ) == false )
                continue;
            CookRecordInternal::touchEntry( _listLayer[layerIndex], path );
            // 뒤 층 히트는 앞의 쓰기 가능 층에 채운다 — 다음 찾기는 가까운 층에서 끝난다. 채우기 실패는 히트를 무르지 않는다(다음에 다시 채운다).
            for ( size_t fillIndex = 0; fillIndex < layerIndex; ++fillIndex )
            {
                const bool bFilled = _listLayer[fillIndex]._access == DerivedDataAccess::ReadOnly ||
                                     CookRecordInternal::writeEntry( makePath( fillIndex, key ), keyDescription, payloadHash, [&]( AtomicFileWriter& writer )
                { return writer.append( outBytes.data(), outBytes.size() ).has_value(); } );
                if ( bFilled == false )
                    SW_LOG_WARNING_ID( "DDC.FillFailed", "DDC: could not fill '%#' from a later layer", makePath( fillIndex, key ).str() );
            }
            return true;
        }
        outBytes.clear();
        return false;
    }

    bool DerivedDataCache::find( uint64 key, string_view keyDescription, const AbsolutePath& outputPath ) const
    {
        for ( size_t layerIndex = 0; layerIndex < _listLayer.size(); ++layerIndex )
        {
            const AbsolutePath path = makePath( layerIndex, key );
            if ( FileUtil::isRegularFile( path ) == false )
                continue;
            // 출력은 임시 파일에 흘려 쓰고 본문 해시가 맞을 때만 바꿔 끼운다 — 어긋난 항목이 출력 자리를 건드리지 않는다.
            AtomicFileWriter   writer;
            const AbsolutePath outputDiskPath = outputPath;
            if ( writer.open( outputDiskPath ).has_value() == false )
            {
                SW_LOG_WARNING_ID( "DDC.OutputNotWritable", "DDC: cannot write '%#' from the cache - treated as a miss", outputPath.str() );
                return false;
            }
            uint64                      payloadHash = 0;
            const DerivedDataEntryState state       = CookRecordInternal::scanEntry(
                path, keyDescription, [&]( const uint8* pData, size_t size )
            { return writer.append( pData, size ).has_value(); }, payloadHash );
            if ( CookRecordInternal::reportEntry( path, state ) == false )
                continue; // writer 가 소멸하며 임시 파일을 지운다
            if ( writer.commit().has_value() == false )
                return false;
            CookRecordInternal::touchEntry( _listLayer[layerIndex], path );
            for ( size_t fillIndex = 0; fillIndex < layerIndex; ++fillIndex )
            {
                const bool bFilled = _listLayer[fillIndex]._access == DerivedDataAccess::ReadOnly ||
                                     CookRecordInternal::writeEntry( makePath( fillIndex, key ), keyDescription, payloadHash, [&]( AtomicFileWriter& fillWriter )
                { return CookRecordInternal::appendFile( fillWriter, outputPath ); } );
                if ( bFilled == false )
                    SW_LOG_WARNING_ID( "DDC.FillFailed", "DDC: could not fill '%#' from a later layer", makePath( fillIndex, key ).str() );
            }
            return true;
        }
        return false;
    }

    bool DerivedDataCache::store( uint64 key, string_view keyDescription, const vector<uint8>& bytes ) const
    {
        const uint64 payloadHash = ContentHash::computeBytes( bytes );
        bool         bAllWritten = true;
        for ( size_t layerIndex = 0; layerIndex < _listLayer.size(); ++layerIndex )
        {
            if ( _listLayer[layerIndex]._access == DerivedDataAccess::ReadOnly )
                continue;
            bAllWritten = CookRecordInternal::writeEntry( makePath( layerIndex, key ), keyDescription, payloadHash, [&]( AtomicFileWriter& writer )
            { return writer.append( bytes.data(), bytes.size() ).has_value(); } ) &&
                          bAllWritten;
        }
        return bAllWritten;
    }

    bool DerivedDataCache::store( uint64 key, string_view keyDescription, const AbsolutePath& sourcePath ) const
    {
        const expected<uint64> payloadHash = ContentHash::computeFileStream( sourcePath );
        if ( payloadHash.has_value() == false )
        {
            SW_LOG_WARNING_ID( "DDC.SourceUnreadable", "DDC: cannot read '%#' to store it - the next run cooks it again", sourcePath.str() );
            return false;
        }
        bool bAllWritten = true;
        for ( size_t layerIndex = 0; layerIndex < _listLayer.size(); ++layerIndex )
        {
            if ( _listLayer[layerIndex]._access == DerivedDataAccess::ReadOnly )
                continue;
            bAllWritten = CookRecordInternal::writeEntry( makePath( layerIndex, key ), keyDescription, *payloadHash, [&]( AtomicFileWriter& writer )
            { return CookRecordInternal::appendFile( writer, sourcePath ); } ) &&
                          bAllWritten;
        }
        return bAllWritten;
    }

    DerivedDataEntryState DerivedDataCache::validateEntry( const AbsolutePath& path, string_view keyDescription, vector<uint8>& outBytes, uint64& outPayloadHash )
    {
        outBytes.clear();
        const DerivedDataEntryState state = CookRecordInternal::scanEntry(
            path, keyDescription,
            [&]( const uint8* pData, size_t size )
        {
            outBytes.insert( outBytes.end(), pData, pData + size );
            return true;
        },
            outPayloadHash );
        if ( state != DerivedDataEntryState::Valid )
            outBytes.clear();
        return state;
    }
} // namespace sw
