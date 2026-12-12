#include "pch.h"

#include "Game/Framework/Runtime/Online/Platform/LocalPlatformServices.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"

namespace sw
{
    LocalPlatformServices::LocalPlatformServices( unique_ptr<ILocalStore> store )
        : _store{ std::move( store ) }
        , _listUnlocked{}
        , _mapStat{}
        , _mapPresence{}
        , _bAchievementsDirty{ SW_FALSE }
        , _bStatsDirty{ SW_FALSE }
        , _bPresenceDirty{ SW_FALSE }
        , _bAchievementsKept{ SW_TRUE }
        , _bStatsKept{ SW_TRUE }
        , _reserved{ 0 }
        , _failedWriteStreak{ 0 }
    {
        SW_ASSERT( _store != nullptr );
        string text;
        if ( readTextSlot( kAchievementsSlot, text ) == false )
            _bAchievementsKept = SW_FALSE;
        StringUtil::forEachLine( text, [this]( string_view line )
        {
            const string_view achievementID = StringUtil::trim( line );
            if ( achievementID.empty() == false && VectorUtil::contains( _listUnlocked, string( achievementID ) ) == false )
                _listUnlocked.push_back( string( achievementID ) );
        } );
        if ( readKeyValueSlot( kStatsSlot, _mapStat ) == false )
            _bStatsKept = SW_FALSE;
    }

    bool LocalPlatformServices::unlockAchievement( string_view achievementID )
    {
        if ( isPlainKey( achievementID ) == false )
            return false;
        if ( VectorUtil::contains( _listUnlocked, string( achievementID ) ) )
            return true; // 이미 풀렸어도 true 다(계약)
        _listUnlocked.push_back( string( achievementID ) );
        _bAchievementsDirty = SW_TRUE;
        return true;
    }

    bool LocalPlatformServices::setStat( string_view statID, int64 value )
    {
        if ( isPlainKey( statID ) == false )
            return false;
        _mapStat[string( statID )] = to_string( value );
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

    bool LocalPlatformServices::setRichPresence( string_view key, string_view value )
    {
        if ( isPlainKey( key ) == false || value.find_first_of( "\r\n" ) != string_view::npos )
            return false;
        _mapPresence[string( key )] = string( value );
        _bPresenceDirty             = SW_TRUE;
        return true;
    }

    bool LocalPlatformServices::requestAuthTicket( string_view identity, vector<uint8>& outTicket )
    {
        (void)identity;
        outTicket.clear();
        return false; // 로컬 플랫폼에는 서버가 확인할 계정이 없다(파일 설명)
    }

    void LocalPlatformServices::update()
    {
        pollWriteCompletions();
        if ( _bAchievementsDirty == SW_TRUE && _bAchievementsKept == SW_TRUE )
        {
            StringBuilder<constant::buffer::kMax1024> text;
            for ( const string& achievementID : _listUnlocked )
            {
                text.appendFormat( "%#\n", achievementID );
            }
            writeTextSlot( kAchievementsSlot, text.view() );
            _bAchievementsDirty = SW_FALSE;
        }
        if ( _bStatsDirty == SW_TRUE && _bStatsKept == SW_TRUE )
        {
            writeKeyValueSlot( kStatsSlot, _mapStat );
            _bStatsDirty = SW_FALSE;
        }
        if ( _bPresenceDirty == SW_TRUE )
        {
            writeKeyValueSlot( kPresenceSlot, _mapPresence );
            _bPresenceDirty = SW_FALSE;
        }
    }

    int64 LocalPlatformServices::getStat( string_view statID ) const
    {
        const auto mapIter = _mapStat.find( string( statID ) );
        int64      value   = 0;
        if ( mapIter == _mapStat.end() || StringUtil::parseInt64( mapIter->second, value ) == false )
            return 0;
        return value;
    }

    bool LocalPlatformServices::isPlainKey( string_view key )
    {
        return key.empty() == false && key.find_first_of( "=\r\n" ) == string_view::npos && StringUtil::trim( key ) == key;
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

    bool LocalPlatformServices::readTextSlot( const utf8* pSlot, string& outText )
    {
        outText.clear();
        const LocalStoreCompletion completion = readSlot( pSlot );
        if ( completion._result == LocalStoreResult::NotFound )
            return true; // 처음 실행이다
        if ( completion._result != LocalStoreResult::Ok )
        {
            SW_LOG_ERROR_ID( "LocalPlatformServices.SlotUnreadable", "Local platform: slot '%#' exists but could not be read (result %#) - it is left untouched and changes of this run are not saved",
                             pSlot, static_cast<uint32>( completion._result ) );
            return false;
        }
        outText.assign( reinterpret_cast<const utf8*>( completion._bytes.data() ), completion._bytes.size() );
        return true;
    }

    void LocalPlatformServices::writeTextSlot( const utf8* pSlot, string_view text )
    {
        const uint8* const pBegin = reinterpret_cast<const uint8*>( text.data() );
        (void)_store->submitWrite( pSlot, vector<uint8>( pBegin, pBegin + text.size() ), LocalStoreWriteParams{} );
    }

    bool LocalPlatformServices::readKeyValueSlot( const utf8* pSlot, map<string, string>& outMapValue )
    {
        string text;
        if ( readTextSlot( pSlot, text ) == false )
            return false;
        StringUtil::forEachLine( text, [&outMapValue]( string_view line )
        {
            const size_t equals = line.find( '=' );
            if ( equals == string_view::npos || equals == 0 )
                return;
            outMapValue[string( StringUtil::trim( line.substr( 0, equals ) ) )] = string( StringUtil::trim( line.substr( equals + 1 ) ) );
        } );
        return true;
    }

    void LocalPlatformServices::writeKeyValueSlot( const utf8* pSlot, const map<string, string>& mapValue )
    {
        StringBuilder<constant::buffer::kMax1024> text;
        for ( const auto& [key, value] : mapValue )
        {
            text.appendFormat( "%#=%#\n", key, value );
        }
        writeTextSlot( pSlot, text.view() );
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
        else if ( completion._slot == kPresenceSlot )
            _bPresenceDirty = SW_TRUE;
    }
} // namespace sw
