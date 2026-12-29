#include "pch.h"

#include "Engine/Data/Content/ContentHash.h"

#include "Core/File/ProcessRoots.h"
#include "Core/Hash/Hash.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/WallClock.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetScanCache.h"

namespace sw
{
    namespace
    {
        struct ContentHashInternal
        {
            /** @brief 1601-01-01 부터 1970-01-01 까지의 밀리초(`FileStat::_writeTime` 의 기원과 유닉스 기원의 차). */
            static constexpr int64 kFileTimeEpochOffsetMs = 11644473600000LL;
            /**
             * @brief 바깥 도구가 이보다 최근에 쓴 파일의 해시는 캐시에 두지 않는다(밀리초). 쓰기 시각은 시계 틱(Windows 약 16 ms) 단위라 그 안에서 같은 크기로 다시 쓰면 도장이 같다.
             * @details 이 프로세스의 쓰기도 이 창을 거친다 — 쓰기 관찰자(`recordOwnWrite`)는 같은 도장의 옛 해시를 지울 뿐이고, 그 틱에 바깥 쓰기가 겹칠 수 있다(git racy-git 과 같은 자리).
             */
            static constexpr int64 kRacyWindowMs = 2000;
            /** @brief `FileStat::_writeTime` 의 100 ns 눈금이 1 ms 에 드는 수입니다. */
            static constexpr uint64 kWriteTicksPerMs = 10000u;

            /** @brief 파일을 조각으로 읽어 해시를 구하고 읽은 바이트를 @p inoutByteCount 에 더합니다(캐시 밖 본체). 못 읽으면 그 오류입니다. */
            static expected<uint64> computeFileHash( const DiskPath& absPath, atomic<uint64>& inoutByteCount )
            {
                uint64                 byteCount = 0;
                const expected<uint64> hash      = ContentHash::computeFileStream( absPath, &byteCount );
                inoutByteCount.fetch_add( byteCount );
                return hash;
            }

            /** @brief 쓰기 관찰자 함수 표가 부르는 받이입니다. `pUser` 는 캐시 서브시스템이다. */
            static void recordOwnWrite( void* pUser, const AbsolutePath& filePath ) { static_cast<ContentHashCacheSubsystem*>( pUser )->recordOwnWrite( filePath ); }

            /** @brief 로컬 캐시 파일을 싣습니다. 못 읽으면 경고합니다. */
            static void loadLocalCache()
            {
                const expected<void> loaded = engine::EngineScopeUtil::getSubsystem<ContentHashCacheSubsystem>().load( ContentHashInternal::makeLocalCachePath() );
                if ( loaded.has_value() == false )
                    SW_LOG_WARNING_ID( "ContentHashCacheSubsystem.LocalCacheDropped", "Content hash cache dropped - every file is hashed again: %#", loaded.error() );
            }

            /** @brief 로컬 영속 캐시 파일(`<프로젝트>/build/Cache/ContentHashCacheSubsystem.bin`)입니다. */
            static AbsolutePath makeLocalCachePath()
            {
                return ProcessRoots::get()._cache.join( "ContentHashCacheSubsystem.bin" );
            }
        };
    } // namespace

    bool ContentHash::isStatStable( const FileStat& fileStat )
    {
        const int64 nowFileTimeMs = WallClock::nowUnixMilliseconds().count() + ContentHashInternal::kFileTimeEpochOffsetMs;
        const int64 writeTimeMs   = static_cast<int64>( fileStat._writeTime / ContentHashInternal::kWriteTicksPerMs );
        return nowFileTimeMs - writeTimeMs > ContentHashInternal::kRacyWindowMs;
    }

    uint64 ContentHash::computeBytesHash( span<const uint8> bytes )
    {
        return appendBytes( kInitialState, bytes.data(), bytes.size() );
    }

    uint64 ContentHash::appendBytes( uint64 state, const uint8* pData, size_t size )
    {
        return Hasher{ state }.add( pData, size ).finish();
    }

    expected<uint64> ContentHash::computeFileStream( const DiskPath& absPath, uint64* pOutByteCount )
    {
        FileStat fileStat{};
        if ( FileUtil::tryGetFileStat( absPath, fileStat ) == false )
            return unexpected( Error{ Error::Type::NotFound, "file cannot be sized for its content hash", absPath.str() } );
        const uint64  fileSize = fileStat._sizeBytes;
        uint64        state    = kInitialState;
        vector<uint8> chunk;
        for ( uint64 offset = 0; offset < fileSize; offset += kStreamChunkBytes )
        {
            if ( FileUtil::readFile( absPath, chunk, ByteRange{ offset, MathUtil::min( kStreamChunkBytes, fileSize - offset ) } ).has_value() == false )
                return unexpected( Error{ Error::Type::ExternalFailure, "file cannot be read for its content hash", absPath.str() } );
            state = appendBytes( state, chunk.data(), chunk.size() );
            if ( pOutByteCount != nullptr )
                *pOutByteCount += chunk.size();
        }
        return state;
    }

    expected<uint64> ContentHash::computeFile( const DiskPath& absPath )
    {
        return engine::EngineScopeUtil::getSubsystem<ContentHashCacheSubsystem>().loadFileHash( absPath );
    }

    void ContentHash::clearCache()
    {
        engine::EngineScopeUtil::getSubsystem<ContentHashCacheSubsystem>().clear();
    }

    uint64 ContentHash::getWriteSerial()
    {
        return engine::EngineScopeUtil::getSubsystem<ContentHashCacheSubsystem>().getWriteSerial();
    }

    ContentHashCacheSubsystem::ContentHashCacheSubsystem()
        : _mutex{}
        , _mapEntry{}
        , _writeSerial{ 0 }
        , _cachePath{}
        , _hashedByteCount{ 0 }
        , _writeObserver{ this, &ContentHashInternal::recordOwnWrite }
        , _writeObserverRegistration{}
    {
    }

    SubsystemInitResult ContentHashCacheSubsystem::initializeSubsystem()
    {
        // 관찰자는 하나다 — 이미 걸려 있으면 다른 서비스 범위가 살아 있는 것이다(같은 프로세스의 두 엔진). 자기 쓰기를 놓치는 캐시로 돌지 않고 멈춘다.
        _writeObserverRegistration = PlatformFileUtil::registerWriteObserver( &_writeObserver );
        if ( _writeObserverRegistration.isActive() == false )
        {
            SW_LOG_ERROR_ID( "ContentHashCacheSubsystem.WriteObserverTaken", "Another file write observer is registered - the content hash cache would miss this process's writes" );
            return SubsystemInitResult::Failed;
        }
        return SubsystemInitResult::Succeeded;
    }

    void ContentHashCacheSubsystem::shutdownSubsystem()
    {
        _writeObserverRegistration.reset();
    }

    string ContentHashCacheSubsystem::makeKey( string_view path )
    {
        return PathUtil::makeComparableDiskPath( path ).str();
    }

    expected<uint64> ContentHashCacheSubsystem::loadFileHash( const DiskPath& absPath )
    {
        const string key = makeKey( absPath.str() );
        FileStat     fileStat{};
        const bool   bHasFileStat = FileUtil::tryGetFileStat( absPath, fileStat );
        uint64       serialSeen   = 0;
        bool         bHadEntry    = false;
        if ( bHasFileStat )
        {
            scoped_lock<mutex> lock{ _mutex };
            const auto         iter = _mapEntry.find( key );
            bHadEntry               = iter != _mapEntry.end();
            if ( bHadEntry )
            {
                serialSeen = iter->second._writeSerial;
                if ( iter->second._fileStat == fileStat && iter->second._hash != 0 )
                    return iter->second._hash; // 자기 쓰기 표(해시 0)면 다시 읽는다
            }
        }

        const expected<uint64> hash = ContentHashInternal::computeFileHash( absPath, _hashedByteCount );
        // 자기 쓰기도 시간 창이 지나야 남긴다 — 쓴 그 틱에 바깥 도구가 같은 크기로 다시 쓰면 도장으로 알 길이 없다(두 프로세스의 순서 없는 경합).
        const bool bHashedWithStat = bHasFileStat && hash.has_value();
        if ( bHashedWithStat == false || ContentHash::isStatStable( fileStat ) == false )
            return hash;
        scoped_lock<mutex> lock{ _mutex };
        // 읽는 사이에 자기 쓰기가 끼었으면(번호가 바뀌었거나 새 표가 생겼다) 읽은 내용이 어느 쓰기의 것인지 모른다 — 남기지 않는다. 바깥 쓰기가 끼었으면 다음 조회의 도장이 달라 다시 읽는다.
        const auto iter             = _mapEntry.find( key );
        const bool bOwnWriteBetween = iter != _mapEntry.end() ? ( bHadEntry == false || iter->second._writeSerial != serialSeen ) : bHadEntry;
        if ( bOwnWriteBetween == false )
            _mapEntry[key] = Entry{ fileStat, *hash, serialSeen };
        return hash;
    }

    uint64 ContentHashCacheSubsystem::getWriteSerial() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _writeSerial;
    }

    void ContentHashCacheSubsystem::recordOwnWrite( const AbsolutePath& filePath )
    {
        const string       key = makeKey( filePath.str() );
        FileStat           fileStat{};
        const bool         bFile = FileUtil::tryGetFileStat( filePath, fileStat );
        scoped_lock<mutex> lock{ _mutex };
        ++_writeSerial;
        if ( bFile )
            _mapEntry[key] = Entry{ fileStat, 0, _writeSerial }; // 해시는 다음 조회가 읽어 채운다(쓰는 길에서 해시하지 않는다 — 수십 MB 팩도 이 길로 쓴다)
        else
            _mapEntry.erase( key ); // 지웠거나 폴더다
    }

    expected<void> ContentHashCacheSubsystem::load( const AbsolutePath& cachePath )
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            _cachePath = cachePath;
        }
        // 파일 틀(머리 · 몸통 해시 · 도장 줄)은 트리 훑기 캐시와 하나다. 줄의 바이트는 해시 8 바이트다.
        AssetScanCache       file{ kCacheVersion };
        const expected<void> loaded = file.load( cachePath );
        if ( loaded.has_value() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "content hash cache cannot be loaded", cachePath.str() } );
        vector<pair<string, Entry>> listLoaded;
        bool                        bMalformed = false;
        file.forEachEntry( [&listLoaded, &bMalformed]( const string& key, const FileStat& fileStat, const vector<uint8>& payload )
        {
            uint64 hash = 0;
            if ( payload.size() == sizeof( hash ) )
                Memory::copy( &hash, payload.data(), sizeof( hash ) );
            if ( hash == 0 )
            {
                bMalformed = true;
                return;
            }
            listLoaded.emplace_back( key, Entry{ fileStat, hash, 0 } );
        } );
        if ( bMalformed )
            return unexpected( Error{ Error::Type::InvalidArgument, "content hash cache is truncated or malformed", cachePath.str() } );
        scoped_lock<mutex> lock{ _mutex };
        for ( const auto& [key, entry] : listLoaded )
        {
            // 이 프로세스가 이미 구한 항목이 이긴다. 키는 다시 접는다 — 접는 규칙이 바뀌기 전 파일의 키가 영영 맞지 않는 죽은 항목으로 남지 않게.
            _mapEntry.emplace( makeKey( key ), entry );
        }
        return {};
    }

    expected<void> ContentHashCacheSubsystem::save() const
    {
        AssetScanCache file{ kCacheVersion };
        AbsolutePath   cachePath;
        {
            scoped_lock<mutex> lock{ _mutex };
            if ( _cachePath.empty() )
                return unexpected( Error{ Error::Type::InvalidArgument, "content hash cache has no path - call load first" } );
            cachePath = _cachePath;
            for ( const auto& [key, entry] : _mapEntry )
            {
                // 해시가 아직 없는 자기 쓰기 표는 싣지 않는다. 저장 시각의 시간 창 안에 고쳐진 도장은 `record` 가 거른다 — 다음 프로세스는 도장만 믿는다.
                if ( entry._hash == 0 )
                    continue;
                vector<uint8> payload( sizeof( entry._hash ) );
                Memory::copy( payload.data(), &entry._hash, sizeof( entry._hash ) );
                file.record( key, entry._fileStat, std::move( payload ) );
            }
        }
        if ( file.save( cachePath ).has_value() == false )
            return unexpected( Error{ Error::Type::ExternalFailure, "content hash cache cannot be written", cachePath.str() } );
        return {};
    }

    void ContentHashCacheSubsystem::clear()
    {
        scoped_lock<mutex> lock{ _mutex };
        _mapEntry = unordered_map<string, Entry>{};
        ++_writeSerial; // "전부 다시 본다"(수동 리로드)는 해시를 기억해 둔 쪽(`ShaderCompileSession`)도 버리게 한다 — 바깥 편집기가 고친 헤더를 시간 창 안에서도 곧바로 본다
    }

    ScopedLocalContentHashCache::ScopedLocalContentHashCache( LocalContentHashCacheUse use )
        : _use{ use }
    {
        ContentHashInternal::loadLocalCache();
    }

    ScopedLocalContentHashCache::~ScopedLocalContentHashCache()
    {
        if ( _use != LocalContentHashCacheUse::LoadAndSave )
            return;
        ContentHashInternal::loadLocalCache();
        const expected<void> saved = engine::EngineScopeUtil::getSubsystem<ContentHashCacheSubsystem>().save();
        if ( saved.has_value() == false )
            SW_LOG_WARNING_ID( "ContentHashCacheSubsystem.LocalCacheNotSaved", "Content hash cache not saved - the next run hashes every file again: %#", saved.error() );
    }

    // 파일 내용 해시 캐시 — 셰이더 컴파일 · 쿠킹이 워커에서 묻는다.
    SW_ENGINE_SUBSYSTEM_SLOT( ContentHashCacheSubsystem );
    SW_ENGINE_SUBSYSTEM( ContentHashCacheSubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
