#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Backend/RHIPipelineCacheFile.h"

#include "Core/Concurrency/scoped_lock.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringBuilder.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHICompiledGraphicsStages.h"

namespace sw
{
    namespace
    {
        constexpr size_t kProgramTableHeaderBytes   = FormatDesc::kHeadBytes + 2 * sizeof( uint64 ); ///< 머리 · 드라이버 키 · 본문 해시
        constexpr size_t kProgramTableMinEntryBytes = sizeof( uint64 ) + sizeof( uint32 ) * 2;       ///< 키 · 형식 · 길이
    } // namespace

    string RHIPipelineCacheFile::makeRelativePath( string_view prefix, uint32 vendorID, uint32 deviceID, uint64 driverVersion )
    {
        StringBuilder<constant::buffer::kMax128> path;
        path.appendFormat( "ShaderCacheSubsystem/%#_%08x_%08x_%016x.bin", prefix, vendorID, deviceID, driverVersion );
        return path.toString();
    }

    RHIPipelineCacheFile::RHIPipelineCacheFile()
        : _path{}
        , _serialize{}
        , _saveInterval{}
        , _lastSave{}
        , _lastSavedBytes{ 0 }
        , _saveTaskGroup{}
    {
    }

    void RHIPipelineCacheFile::open( const AbsolutePath& path, Duration saveInterval, RHIPipelineCacheSerializeDelegate serialize, vector<uint8>& outBytes )
    {
        SW_ASSERT( saveInterval > Duration::zero() && serialize.isBound() );
        _path         = path;
        _serialize    = std::move( serialize );
        _saveInterval = saveInterval;
        outBytes.clear();
        if ( FileUtil::exists( _path ) && FileUtil::readFile( _path, outBytes ).has_value() == false )
            outBytes.clear(); // 못 읽으면 빈 캐시로 시작한다(이유는 readFile 이 남겼다)
        _lastSave       = MonotonicClock::now();
        _lastSavedBytes = static_cast<uint64>( outBytes.size() );
    }

    bool RHIPipelineCacheFile::isIntervalPassed() const
    {
        return isOpen() && engine::EngineScopeUtil::isEveryEngineSubsystemBound() && MonotonicClock::now() - _lastSave >= _saveInterval;
    }

    void RHIPipelineCacheFile::saveIfDue( uint64 cacheBytes )
    {
        if ( isIntervalPassed() == false )
            return;
        const MonotonicNanoseconds now = MonotonicClock::now();
        if ( isPeriodicSaveDue( now, _lastSave, _saveInterval, cacheBytes, _lastSavedBytes ) )
        {
            TaskSubsystem& taskManager = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
            if ( taskManager.isTaskGroupComplete( _saveTaskGroup ) == false )
                return; // 앞 저장이 아직 쓰는 중이다(느린 디스크) — 시각을 옮기지 않아 다음 프레임에 다시 본다
            TaskHandle saveTask = taskManager.emplaceTask( "RHIPipelineCacheSave", SW_DELEGATE_METHOD( TaskDelegate, &RHIPipelineCacheFile::write, this ) );
            taskManager.addToTaskGroup( _saveTaskGroup, saveTask, "RHIPipelineCacheSave" );
            saveTask.submit();
            _lastSavedBytes = cacheBytes;
        }
        _lastSave = now;
    }

    void RHIPipelineCacheFile::saveAndClose()
    {
        if ( isOpen() == false )
            return;
        waitForPendingSave();
        write();
        _serialize = RHIPipelineCacheSerializeDelegate{};
    }

    void RHIPipelineCacheFile::closeWithoutSaving()
    {
        if ( isOpen() == false )
            return;
        waitForPendingSave();
        _serialize = RHIPipelineCacheSerializeDelegate{};
    }

    void RHIPipelineCacheFile::waitForPendingSave()
    {
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().waitTaskGroup( _saveTaskGroup, "RHIPipelineCacheFile::waitForPendingSave" );
    }

    void RHIPipelineCacheFile::write()
    {
        // 캐시를 내지 못하면(오류는 백엔드가 남겼다) 저장만 건너뛴다 — 다음 실행이 파이프라인을 새로 만들 뿐이다.
        vector<uint8> listCacheData;
        if ( _serialize( listCacheData ) == false || listCacheData.empty() )
            return;
        // 새 파이프라인이 없던 실행은 같은 바이트다 — 다시 쓰지 않는다. 드라이버가 같은 내용에 다른 바이트를 내면 쓴다.
        vector<uint8> listSavedData;
        const bool    bUnchanged = FileUtil::exists( _path ) && FileUtil::readFile( _path, listSavedData ).has_value() && listSavedData.size() == listCacheData.size() &&
                                   Memory::compare( listSavedData.data(), listCacheData.data(), listCacheData.size() ) == 0;
        if ( bUnchanged )
            SW_LOG_INFO_ID( "RHI.PipelineCacheUnchanged", "Pipeline cache unchanged (%# bytes) - not saved.", listCacheData.size() );
        else if ( FileUtil::writeFile( _path, listCacheData ).has_value() )
            SW_LOG_INFO_ID( "RHI.SavedPipelineCacheBytes", "Saved pipeline cache (%# bytes).", listCacheData.size() );
        else
            SW_LOG_WARNING_ID( "RHI.CouldNotSavePipelineCache", "Could not save the pipeline cache - the next run builds pipelines from scratch" );
    }

    uint64 RHIProgramBinaryTable::computeDriverHash( string_view vendor, string_view renderer, string_view version )
    {
        return Hasher{}.add( vendor, TextCase::Exact ).add( renderer, TextCase::Exact ).add( version, TextCase::Exact ).finish();
    }

    uint64 RHIProgramBinaryTable::computeProgramKey( uint64 driverHash, std::initializer_list<const RHICompiledShaderStage*> listStage )
    {
        Hasher hasher;
        hasher.add( driverHash ).add( static_cast<uint32>( listStage.size() ) );
        for ( const RHICompiledShaderStage* pStage : listStage )
        {
            hasher.add( pStage->_entryPoint, TextCase::Exact ).add( static_cast<uint64>( pStage->_bytecode.size() ) );
            hasher.add( pStage->_bytecode.data(), pStage->_bytecode.size() );
        }
        return hasher.finish();
    }

    RHIProgramBinaryTable::RHIProgramBinaryTable( uint64 maxBytes )
        : _mutex{}
        , _mapEntry{}
        , _byteCount{ 0 }
        , _maxBytes{ maxBytes }
    {
    }

    expected<void> RHIProgramBinaryTable::load( const vector<uint8>& bytes, uint64 driverHash )
    {
        const scoped_lock<mutex> lock{ _mutex };
        _mapEntry.clear();
        _byteCount = 0;
        if ( bytes.empty() )
            return {};
        ByteReader     reader{ bytes.data(), bytes.size() };
        expected<void> head             = kFormat.check( reader, kProgramTableHeaderBytes );
        const uint64   fileDriverHash   = reader.readUint64();
        const uint64   expectedBodyHash = reader.readUint64();
        if ( head.has_value() == false )
            return head;
        if ( fileDriverHash != driverHash )
            return {}; // 다른 드라이버의 파일이다 — 다음 저장이 덮는다
        if ( ContentHash::computeBytesHash( { bytes.data() + kProgramTableHeaderBytes, bytes.size() - kProgramTableHeaderBytes } ) != expectedBodyHash )
            return unexpected( Error{ Error::Type::InvalidArgument, "program binary cache is corrupt" } );
        struct LoadedEntry
        {
            vector<uint8> _binary;
            uint64        _key{ 0 };
            uint32        _binaryFormat{ 0 };
        };
        vector<LoadedEntry> listLoaded;
        const bool          bRead = reader.readCountedList( listLoaded, kProgramTableMinEntryBytes, [&reader]( LoadedEntry& outLoaded )
        {
            outLoaded._key          = reader.readUint64();
            outLoaded._binaryFormat = reader.readUint32();
            outLoaded._binary       = reader.readByteVector();
        } );
        if ( bRead == false || reader.isFullyRead() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "program binary cache is truncated or malformed" } );
        for ( LoadedEntry& loaded : listLoaded )
        {
            storeLocked( loaded._key, loaded._binaryFormat, std::move( loaded._binary ) );
        }
        return {};
    }

    bool RHIProgramBinaryTable::serialize( uint64 driverHash, vector<uint8>& outBytes ) const
    {
        const scoped_lock<mutex> lock{ _mutex };
        outBytes.clear();
        if ( _mapEntry.empty() )
            return false;
        ByteWriter writer{ outBytes };
        kFormat.write( outBytes );
        writer.writeUint64( driverHash );
        const size_t hashOffset = writer.getByteCount();
        writer.writeUint64( 0 );
        writer.writeUint32( static_cast<uint32>( _mapEntry.size() ) );
        for ( const auto& [key, entry] : _mapEntry )
        {
            writer.writeUint64( key );
            writer.writeUint32( entry._binaryFormat );
            writer.writeByteVector( entry._binary );
        }
        writer.writePodAt( hashOffset, ContentHash::computeBytesHash( { outBytes.data() + kProgramTableHeaderBytes, outBytes.size() - kProgramTableHeaderBytes } ) );
        return writer.hasFailed() == false;
    }

    bool RHIProgramBinaryTable::tryGet( uint64 key, uint32& outBinaryFormat, vector<uint8>& outBinary ) const
    {
        const scoped_lock<mutex> lock{ _mutex };
        const auto               iter = _mapEntry.find( key );
        if ( iter == _mapEntry.end() )
            return false;
        outBinaryFormat = iter->second._binaryFormat;
        outBinary       = iter->second._binary;
        return true;
    }

    void RHIProgramBinaryTable::store( uint64 key, uint32 binaryFormat, vector<uint8> binary )
    {
        const scoped_lock<mutex> lock{ _mutex };
        storeLocked( key, binaryFormat, std::move( binary ) );
    }

    void RHIProgramBinaryTable::remove( uint64 key )
    {
        const scoped_lock<mutex> lock{ _mutex };
        const auto               iter = _mapEntry.find( key );
        if ( iter == _mapEntry.end() )
            return;
        _byteCount -= iter->second._binary.size();
        _mapEntry.erase( key );
    }

    uint64 RHIProgramBinaryTable::getByteCount() const
    {
        const scoped_lock<mutex> lock{ _mutex };
        return _byteCount;
    }

    void RHIProgramBinaryTable::storeLocked( uint64 key, uint32 binaryFormat, vector<uint8>&& binary )
    {
        if ( binary.empty() || binary.size() > _maxBytes )
            return;
        const auto iter = _mapEntry.find( key );
        if ( iter != _mapEntry.end() )
        {
            _byteCount -= iter->second._binary.size();
            _mapEntry.erase( key );
        }
        if ( _byteCount + binary.size() > _maxBytes )
        {
            _mapEntry.clear(); // shortcut 은 `kDefaultMaxBytes` 주석
            _byteCount = 0;
        }
        _byteCount += binary.size();
        Entry& entry        = _mapEntry[key];
        entry._binary       = std::move( binary );
        entry._binaryFormat = binaryFormat;
    }
} // namespace sw
