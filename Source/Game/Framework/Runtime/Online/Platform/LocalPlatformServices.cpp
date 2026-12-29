#include "pch.h"

#include "Game/Framework/Runtime/Online/Platform/LocalPlatformServices.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/FormatDesc.h"

namespace sw
{
    namespace
    {
        struct LocalPlatformServicesInternal
        {
            /** @brief 업적 슬롯의 틀입니다: 머리 · 개수 · (글 길이 + 글) 반복. */
            static constexpr StateFormatDesc kAchievementsFormat{ "SWPA" };
            /** @brief 통계 슬롯의 틀입니다: 머리 · 개수 · (글 길이 + 글 + int64) 반복. */
            static constexpr StateFormatDesc kStatsFormat{ "SWPS" };
            static constexpr size_t          kMinAchievementBytes = sizeof( uint32 );                   ///< 빈 글의 길이 칸
            static constexpr size_t          kMinStatBytes        = sizeof( uint32 ) + sizeof( int64 ); ///< 빈 이름의 길이 칸 + 값

            struct StatEntry
            {
                string _id;
                int64  _value{ 0 };
            };

            /** @brief 슬롯 바이트(틀 머리 · 개수 · 항목)를 @p outList 에 풉니다. 틀이 다르거나 잘렸으면 까닭을 남기고 false 입니다. */
            template <typename TEntry, typename TReadEntry>
            [[nodiscard]] static bool decodeList( const vector<uint8>& bytes, const StateFormatDesc& format, const utf8* pSlot, size_t minEntryBytes, vector<TEntry>& outList, const TReadEntry& readEntry )
            {
                ByteReader reader{ bytes.data(), bytes.size() };
                if ( format.read( reader, pSlot ) == false )
                    return false;
                const bool bRead = reader.readCountedList( outList, minEntryBytes, [&reader, &readEntry]( TEntry& outEntry )
                { readEntry( reader, outEntry ); } );
                if ( bRead == false || reader.isFullyRead() == false )
                {
                    SW_LOG_ERROR_ID( "LocalPlatformServices.SlotNotParsed", "Local platform: slot '%#' is cut or malformed - it is left untouched and changes of this run are not saved", pSlot );
                    return false;
                }
                return true;
            }

            /** @brief `decodeList` 의 짝입니다. 4 GiB 를 넘는 글이 있으면 까닭을 남기고 false 입니다. */
            template <typename TList, typename TWriteEntry>
            [[nodiscard]] static bool encodeList( const TList& list, const StateFormatDesc& format, const utf8* pSlot, vector<uint8>& outBytes, const TWriteEntry& writeEntry )
            {
                format.write( outBytes );
                ByteWriter writer{ outBytes };
                writer.writeUint32( static_cast<uint32>( list.size() ) );
                for ( const auto& entry : list )
                {
                    writeEntry( writer, entry );
                }
                if ( writer.hasFailed() )
                {
                    SW_LOG_ERROR_ID( "LocalPlatformServices.SlotNotEncoded", "Local platform: slot '%#' has a name longer than 4 GiB - not written", pSlot );
                    return false;
                }
                return true;
            }
        };
    } // namespace

    LocalPlatformServices::LocalPlatformServices( unique_ptr<ILocalStore> store )
        : _store{ std::move( store ) }
        , _listUnlocked{}
        , _mapStat{}
        , _bAchievementsDirty{ SW_FALSE }
        , _bStatsDirty{ SW_FALSE }
        , _bAchievementsKept{ SW_TRUE }
        , _bStatsKept{ SW_TRUE }
        , _reserved{ 0 }
        , _failedWriteStreak{ 0 }
    {
        SW_ASSERT( _store != nullptr );
        if ( loadAchievements() == false )
            _bAchievementsKept = SW_FALSE;
        if ( loadStats() == false )
            _bStatsKept = SW_FALSE;
    }

    bool LocalPlatformServices::unlockAchievement( string_view achievementID )
    {
        if ( achievementID.empty() )
            return false;
        if ( VectorUtil::addUnique( _listUnlocked, achievementID ) == false )
            return true; // 이미 풀렸어도 true 다(계약)
        _bAchievementsDirty = SW_TRUE;
        return true;
    }

    bool LocalPlatformServices::setStat( string_view statID, int64 value )
    {
        if ( statID.empty() )
            return false;
        _mapStat[string( statID )] = value;
        _bStatsDirty               = SW_TRUE;
        return true;
    }

    string LocalPlatformServices::makeCloudSlotName( string_view fileName )
    {
        string slot( kCloudSlotPrefix );
        slot.append( fileName.data(), fileName.size() );
        return slot;
    }

    bool LocalPlatformServices::writeCloudFile( string_view fileName, vector<uint8> bytes )
    {
        const string slot = makeCloudSlotName( fileName );
        if ( ILocalStore::isValidSlotName( slot ) == false )
            return false;
        (void)_store->submitWrite( slot, std::move( bytes ), LocalStoreWriteParams{} );
        return true;
    }

    ReadResult LocalPlatformServices::readCloudFile( string_view fileName, vector<uint8>& outBytes )
    {
        outBytes.clear();
        const string slot = makeCloudSlotName( fileName );
        if ( ILocalStore::isValidSlotName( slot ) == false )
            return ReadResult::Invalid;
        LocalStoreResult storeResult{};
        const ReadResult result = readSlotBytes( slot, outBytes, storeResult );
        if ( result == ReadResult::Invalid )
            SW_LOG_WARNING_ID( "LocalPlatformServices.CloudFileUnreadable", "Local platform: cloud slot '%#' exists but could not be read (result %#)", slot, static_cast<uint32>( storeResult ) );
        return result;
    }

    void LocalPlatformServices::update()
    {
        pollWriteCompletions();
        if ( _bAchievementsDirty == SW_TRUE && _bAchievementsKept == SW_TRUE )
        {
            saveAchievements();
            _bAchievementsDirty = SW_FALSE;
        }
        if ( _bStatsDirty == SW_TRUE && _bStatsKept == SW_TRUE )
        {
            saveStats();
            _bStatsDirty = SW_FALSE;
        }
    }

    LocalStoreCompletion LocalPlatformServices::readSlot( string_view slot )
    {
        const uint64                 requestID = _store->submitRead( slot, LocalStoreSeal::None );
        const Deadline               deadline  = Deadline::after( ClockReference::realTime(), Duration::fromMilliseconds( kReadTimeoutMs ) );
        vector<LocalStoreCompletion> listCompletion;
        while ( true )
        {
            listCompletion.clear();
            (void)_store->pollCompletions( listCompletion );
            for ( LocalStoreCompletion& completion : listCompletion )
            {
                // 완료는 맡긴 순서로 오고 읽기 뒤에 맡긴 일은 없다 - 앞의 쓰기만 넘기면 된다.
                if ( completion._requestID == requestID )
                    return std::move( completion );
                handleWriteCompletion( completion );
            }
            // 남은 일 수는 맡긴 뒤 거두지 않은 요청 수다. 0 인데 답이 없으면 저장소가 요청을 잃었다(완료를 늘 돌려준다는 계약 위반).
            const bool bLost = _store->getPendingCount() == 0;
            if ( bLost || deadline.isExpired() )
            {
                SW_LOG_ERROR_ID( "LocalPlatformServices.SlotReadLost", "Local platform: the store %# the read of slot '%#' - treated as an I/O error",
                                 bLost ? "dropped" : "did not finish within the timeout", slot );
                LocalStoreCompletion failed;
                failed._slot      = string( slot );
                failed._requestID = requestID;
                failed._result    = LocalStoreResult::IOError;
                failed._operation = LocalStoreOperation::Read;
                return failed;
            }
            _store->waitForCompletion( deadline.getRemaining() ); // 저장소가 완료를 쌓으면 깬다
        }
    }

    ReadResult LocalPlatformServices::readSlotBytes( string_view slot, vector<uint8>& outBytes, LocalStoreResult& outStoreResult )
    {
        outBytes.clear();
        LocalStoreCompletion completion = readSlot( slot );
        outStoreResult                  = completion._result;
        if ( completion._result == LocalStoreResult::NotFound )
            return ReadResult::Missing;
        if ( completion._result != LocalStoreResult::Ok )
            return ReadResult::Invalid;
        outBytes = std::move( completion._bytes );
        return ReadResult::Read;
    }

    ReadResult LocalPlatformServices::readPlayerSlot( const utf8* pSlot, vector<uint8>& outBytes )
    {
        LocalStoreResult storeResult{};
        const ReadResult result = readSlotBytes( pSlot, outBytes, storeResult );
        if ( result == ReadResult::Invalid )
        {
            SW_LOG_ERROR_ID( "LocalPlatformServices.SlotUnreadable", "Local platform: slot '%#' exists but could not be read (result %#) - it is left untouched and changes of this run are not saved",
                             pSlot, static_cast<uint32>( storeResult ) );
        }
        return result;
    }

    bool LocalPlatformServices::loadAchievements()
    {
        using Internal = LocalPlatformServicesInternal;
        vector<uint8>    bytes;
        const ReadResult result = readPlayerSlot( kAchievementsSlot, bytes );
        if ( result != ReadResult::Read )
            return result == ReadResult::Missing; // 없으면 처음 실행이다
        vector<string> listLoaded;
        const bool     bDecoded = Internal::decodeList( bytes, Internal::kAchievementsFormat, kAchievementsSlot, Internal::kMinAchievementBytes, listLoaded,
                                                        []( ByteReader& reader, string& outID )
        { outID = reader.readString(); } );
        if ( bDecoded == false )
            return false;
        for ( const string& achievementID : listLoaded )
        {
            if ( achievementID.empty() == false )
                VectorUtil::addUnique( _listUnlocked, achievementID );
        }
        return true;
    }

    bool LocalPlatformServices::loadStats()
    {
        using Internal = LocalPlatformServicesInternal;
        vector<uint8>    bytes;
        const ReadResult result = readPlayerSlot( kStatsSlot, bytes );
        if ( result != ReadResult::Read )
            return result == ReadResult::Missing; // 없으면 처음 실행이다
        vector<Internal::StatEntry> listLoaded;
        const bool                  bDecoded = Internal::decodeList( bytes, Internal::kStatsFormat, kStatsSlot, Internal::kMinStatBytes, listLoaded,
                                                                     []( ByteReader& reader, Internal::StatEntry& outStat )
        {
            outStat._id    = reader.readString();
            outStat._value = reader.readInt64();
        } );
        if ( bDecoded == false )
            return false;
        for ( Internal::StatEntry& stat : listLoaded )
        {
            if ( stat._id.empty() == false )
                _mapStat[std::move( stat._id )] = stat._value;
        }
        return true;
    }

    void LocalPlatformServices::saveAchievements()
    {
        using Internal = LocalPlatformServicesInternal;
        vector<uint8> bytes;
        const bool    bEncoded = Internal::encodeList( _listUnlocked, Internal::kAchievementsFormat, kAchievementsSlot, bytes,
                                                       []( ByteWriter& writer, const string& achievementID )
        { writer.writeString( achievementID ); } );
        if ( bEncoded == false )
            return;
        (void)_store->submitWrite( kAchievementsSlot, std::move( bytes ), LocalStoreWriteParams{} );
    }

    void LocalPlatformServices::saveStats()
    {
        using Internal = LocalPlatformServicesInternal;
        vector<uint8> bytes;
        const bool    bEncoded = Internal::encodeList( _mapStat, Internal::kStatsFormat, kStatsSlot, bytes,
                                                       []( ByteWriter& writer, const auto& stat )
        {
            writer.writeString( stat.first );
            writer.writeInt64( stat.second );
        } );
        if ( bEncoded == false )
            return;
        (void)_store->submitWrite( kStatsSlot, std::move( bytes ), LocalStoreWriteParams{} );
    }

    void LocalPlatformServices::pollWriteCompletions()
    {
        vector<LocalStoreCompletion> listCompletion;
        (void)_store->pollCompletions( listCompletion );
        for ( const LocalStoreCompletion& completion : listCompletion )
        {
            handleWriteCompletion( completion );
        }
    }

    void LocalPlatformServices::handleWriteCompletion( const LocalStoreCompletion& completion )
    {
        if ( completion._operation != LocalStoreOperation::Write )
            return;
        if ( completion._result == LocalStoreResult::Ok )
        {
            _failedWriteStreak = 0;
            return;
        }
        // 실패가 이어지면(읽기 전용 · 가득 찬 디스크) 다시 쓰기 · 경고를 멈춘다. 그대로 두면 완료가 올 때마다 다시 쓰고 경고를 쌓는다.
        if ( _failedWriteStreak >= kMaxWriteRetries )
            return;
        ++_failedWriteStreak;
        if ( _failedWriteStreak == kMaxWriteRetries )
        {
            SW_LOG_ERROR_ID( "LocalPlatformServices.SlotWritesGaveUp", "Local platform: slot '%#' could not be written (result %#) %# times in a row - not retried until the next change",
                             completion._slot, static_cast<uint32>( completion._result ), static_cast<uint32>( kMaxWriteRetries ) );
            return;
        }
        SW_LOG_WARNING_ID( "LocalPlatformServices.SlotNotSaved", "Local platform: slot '%#' could not be written (result %#) - tried again on the next update", completion._slot,
                           static_cast<uint32>( completion._result ) );
        // 클라우드 파일은 바이트를 들고 있지 않아 부르는 쪽(다음 저장)이 다시 쓴다.
        if ( completion._slot == kAchievementsSlot )
            _bAchievementsDirty = SW_TRUE;
        else if ( completion._slot == kStatsSlot )
            _bStatsDirty = SW_TRUE;
    }
} // namespace sw
