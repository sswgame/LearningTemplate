#include "pch.h"

#include "Game/Framework/Runtime/Online/Platform/LocalPlatformServices.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/FormatDesc.h"

namespace sw
{
    namespace
    {
        struct LocalPlatformServicesInternal
        {
            /** @brief 업적 슬롯의 틀입니다: 머리 · 개수 · (글 길이 + 글) 반복. 옛 판을 읽지 않는다(배포 전이라 글 줄 형식의 호환 껍데기를 두지 않는다). */
            static constexpr FormatDesc kAchievementsFormat{ "SWPA" };
            /** @brief 통계 슬롯의 틀입니다: 머리 · 개수 · (글 길이 + 글 + int64) 반복. */
            static constexpr FormatDesc kStatsFormat{ "SWPS" };
            static constexpr size_t     kMinAchievementBytes = sizeof( uint32 );                   ///< 빈 글의 길이 칸
            static constexpr size_t     kMinStatBytes        = sizeof( uint32 ) + sizeof( int64 ); ///< 빈 이름의 길이 칸 + 값

            struct StatEntry
            {
                string _id;
                int64  _value{ 0 };
            };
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
        if ( VectorUtil::contains( _listUnlocked, string( achievementID ) ) )
            return true; // 이미 풀렸어도 true 다(계약)
        _listUnlocked.push_back( string( achievementID ) );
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

    bool LocalPlatformServices::writeCloudFile( string_view fileName, const vector<uint8>& bytes )
    {
        string slot( kCloudSlotPrefix );
        slot.append( fileName.data(), fileName.size() );
        if ( ILocalStore::isValidSlotName( slot ) == false )
            return false;
        (void)_store->submitWrite( slot, bytes, LocalStoreWriteParams{} );
        return true;
    }

    bool LocalPlatformServices::readCloudFile( string_view fileName, vector<uint8>& outBytes )
    {
        outBytes.clear();
        string slot( kCloudSlotPrefix );
        slot.append( fileName.data(), fileName.size() );
        if ( ILocalStore::isValidSlotName( slot ) == false )
            return false;
        LocalStoreCompletion completion = readSlot( slot );
        if ( completion._result == LocalStoreResult::Ok )
        {
            outBytes = std::move( completion._bytes );
            return true;
        }
        if ( completion._result != LocalStoreResult::NotFound )
            SW_LOG_WARNING_ID( "LocalPlatformServices.CloudFileUnreadable", "Local platform: cloud slot '%#' exists but could not be read (result %#)", slot, static_cast<uint32>( completion._result ) );
        return false;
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

    int64 LocalPlatformServices::getStat( string_view statID ) const
    {
        const auto mapIter = _mapStat.find( string( statID ) );
        return mapIter == _mapStat.end() ? 0 : mapIter->second;
    }

    LocalStoreCompletion LocalPlatformServices::readSlot( string_view slot )
    {
        const uint64                 requestID = _store->submitRead( slot, LocalStoreSeal::None );
        const Deadline               deadline  = Deadline::after( SystemMonotonicClock::get(), Duration::fromMilliseconds( kReadTimeoutMs ) );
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

    bool LocalPlatformServices::readSlotBytes( const utf8* pSlot, vector<uint8>& outBytes )
    {
        outBytes.clear();
        const LocalStoreCompletion completion = readSlot( pSlot );
        if ( completion._result == LocalStoreResult::NotFound )
            return true; // 처음 실행이다
        if ( completion._result != LocalStoreResult::Ok )
        {
            SW_LOG_ERROR_ID( "LocalPlatformServices.SlotUnreadable", "Local platform: slot '%#' exists but could not be read (result %#) - it is left untouched and changes of this run are not saved",
                             pSlot, static_cast<uint32>( completion._result ) );
            return false;
        }
        outBytes = completion._bytes;
        return true;
    }

    bool LocalPlatformServices::loadAchievements()
    {
        using Internal = LocalPlatformServicesInternal;
        vector<uint8> bytes;
        if ( readSlotBytes( kAchievementsSlot, bytes ) == false )
            return false;
        if ( bytes.empty() )
            return true; // 처음 실행이다
        ByteReader reader{ bytes.data(), bytes.size() };
        if ( Internal::kAchievementsFormat.read( reader, kAchievementsSlot ) == false )
            return false;
        vector<string> listLoaded;
        const bool     bRead = reader.readCountedList( listLoaded, Internal::kMinAchievementBytes, [&reader]( string& outID )
            { outID = reader.readString(); } );
        if ( bRead == false || reader.isFullyRead() == false )
        {
            SW_LOG_ERROR_ID( "LocalPlatformServices.SlotNotParsed", "Local platform: slot '%#' is cut or malformed - it is left untouched and changes of this run are not saved", kAchievementsSlot );
            return false;
        }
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
        vector<uint8> bytes;
        if ( readSlotBytes( kStatsSlot, bytes ) == false )
            return false;
        if ( bytes.empty() )
            return true; // 처음 실행이다
        ByteReader reader{ bytes.data(), bytes.size() };
        if ( Internal::kStatsFormat.read( reader, kStatsSlot ) == false )
            return false;
        vector<Internal::StatEntry> listLoaded;
        const bool                  bRead = reader.readCountedList( listLoaded, Internal::kMinStatBytes, [&reader]( Internal::StatEntry& outStat )
                         {
            outStat._id    = reader.readString();
            outStat._value = reader.readInt64();
        } );
        if ( bRead == false || reader.isFullyRead() == false )
        {
            SW_LOG_ERROR_ID( "LocalPlatformServices.SlotNotParsed", "Local platform: slot '%#' is cut or malformed - it is left untouched and changes of this run are not saved", kStatsSlot );
            return false;
        }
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
        Internal::kAchievementsFormat.write( bytes );
        ByteWriter writer{ bytes };
        writer.writeUint32( static_cast<uint32>( _listUnlocked.size() ) );
        for ( const string& achievementID : _listUnlocked )
        {
            writer.writeString( achievementID );
        }
        if ( writer.hasFailed() )
        {
            SW_LOG_ERROR_ID( "LocalPlatformServices.SlotNotEncoded", "Local platform: slot '%#' has a name longer than 4 GiB - not written", kAchievementsSlot );
            return;
        }
        (void)_store->submitWrite( kAchievementsSlot, std::move( bytes ), LocalStoreWriteParams{} );
    }

    void LocalPlatformServices::saveStats()
    {
        using Internal = LocalPlatformServicesInternal;
        vector<uint8> bytes;
        Internal::kStatsFormat.write( bytes );
        ByteWriter writer{ bytes };
        writer.writeUint32( static_cast<uint32>( _mapStat.size() ) );
        for ( const auto& [statID, value] : _mapStat )
        {
            writer.writeString( statID );
            writer.writeInt64( value );
        }
        if ( writer.hasFailed() )
        {
            SW_LOG_ERROR_ID( "LocalPlatformServices.SlotNotEncoded", "Local platform: slot '%#' has a name longer than 4 GiB - not written", kStatsSlot );
            return;
        }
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
