#include "pch.h"

#include "Engine/Graphics/Shader/Reflection/ShaderReflectionLibrary.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Graphics/Shader/Reflection/ShaderReflectionData.h"
#include "Engine/Serialization/Serializer/Archive.h"

namespace sw
{
    namespace
    {
        /// @brief 매니페스트 형식입니다. 쿠킹하는 쪽과 읽는 쪽이 이 파일에 함께 있어 판은 여기 하나만 올린다.
        constexpr FormatDesc kFormat{ "SRFM", 3 };

        void writeVariableInternal( Archive& archive, const ShaderVariableInfo& variable )
        {
            archive << string_view( variable._name );
            archive << variable._offset;
            archive << variable._size;
            archive << static_cast<uint8>( variable._scalar );
            archive << variable._rows;
            archive << variable._columns;
        }

        /** @brief 변수 하나를 읽습니다. 모르는 수 종류이거나 행 · 열이 0 이면 false 입니다(조용히 `Unknown` 으로 두지 않는다). */
        [[nodiscard]] bool readVariableInternal( Archive& archive, ShaderVariableInfo& outVariable )
        {
            archive >> outVariable._name;
            archive >> outVariable._offset;
            archive >> outVariable._size;
            uint8 scalar{ 0 };
            archive >> scalar;
            archive >> outVariable._rows;
            archive >> outVariable._columns;
            const bool bEmptyShape = outVariable._rows == 0 || outVariable._columns == 0;
            if ( scalar >= static_cast<uint8>( ShaderScalarKind::Count ) || bEmptyShape )
                return false;
            outVariable._scalar = static_cast<ShaderScalarKind>( scalar );
            return true;
        }

        void writeReflectionInternal( Archive& archive, const ShaderReflectionData& reflection )
        {
            archive << static_cast<uint32>( reflection._listConstantBuffer.size() );
            for ( const ShaderBufferInfo& buffer : reflection._listConstantBuffer )
            {
                archive << string_view( buffer._name );
                archive << buffer._registerSpace;
                archive << buffer._bindPoint;
                archive << buffer._totalSize;
                archive << static_cast<uint32>( buffer._listVariable.size() );
                for ( const ShaderVariableInfo& variable : buffer._listVariable )
                {
                    writeVariableInternal( archive, variable );
                }
            }

            archive << static_cast<uint32>( reflection._listResource.size() );
            for ( const ShaderReflectedBinding& resource : reflection._listResource )
            {
                archive << string_view( resource._name );
                archive << static_cast<uint8>( resource._kind );
                archive << resource._registerSpace;
                archive << resource._bindPoint;
                archive << resource._bindCount;
            }

            archive << static_cast<uint32>( reflection._listStructuredElement.size() );
            for ( const ShaderBufferInfo& element : reflection._listStructuredElement )
            {
                archive << string_view( element._name );
                archive << element._registerSpace;
                archive << element._bindPoint;
                archive << element._totalSize;
                archive << static_cast<uint32>( element._listVariable.size() );
                for ( const ShaderVariableInfo& variable : element._listVariable )
                {
                    writeVariableInternal( archive, variable );
                }
            }
            archive << static_cast<uint32>( reflection._listVertexInput.size() );
            for ( const ShaderVertexInputInfo& input : reflection._listVertexInput )
            {
                archive << string_view( input._semantic );
                archive << input._semanticIndex;
                archive << input._location;
            }
            archive << reflection._groupSize._x;
            archive << reflection._groupSize._y;
            archive << reflection._groupSize._z;
            archive << reflection._groupSharedBytes;
            archive << reflection._pushConstantBytes;
        }

        [[nodiscard]] bool readReflectionInternal( Archive& archive, ShaderReflectionData& outReflection )
        {
            // 원소의 최소 바이트: 이름 길이 + 안의 개수(버퍼 · 요소), 이름 길이 + 다음 4 바이트 칸(변수 · 바인딩).
            constexpr uint32 kMinElementBytes = sizeof( uint32 ) * 2;

            uint32 bufferCount{ 0 };
            bufferCount = archive.readCount( kMinElementBytes );
            if ( archive.isError() )
                return false;

            outReflection._listConstantBuffer.resize( bufferCount );
            for ( ShaderBufferInfo& buffer : outReflection._listConstantBuffer )
            {
                archive >> buffer._name;
                archive >> buffer._registerSpace;
                archive >> buffer._bindPoint;
                archive >> buffer._totalSize;

                uint32 variableCount{ 0 };
                variableCount = archive.readCount( kMinElementBytes );
                if ( archive.isError() )
                    return false;

                buffer._listVariable.resize( variableCount );
                for ( ShaderVariableInfo& variable : buffer._listVariable )
                {
                    if ( readVariableInternal( archive, variable ) == false )
                        return false;
                }
            }

            uint32 resourceCount{ 0 };
            resourceCount = archive.readCount( kMinElementBytes );
            if ( archive.isError() )
                return false;

            outReflection._listResource.resize( resourceCount );
            for ( ShaderReflectedBinding& resource : outReflection._listResource )
            {
                archive >> resource._name;
                uint8 kind{ 0 };
                archive >> kind;
                if ( kind > static_cast<uint8>( ShaderBindingKind::Unknown ) )
                    return false; // 모르는 종류 — 읽기 실패로 센다(조용히 Unknown 으로 두지 않는다)
                resource._kind = static_cast<ShaderBindingKind>( kind );
                archive >> resource._registerSpace;
                archive >> resource._bindPoint;
                archive >> resource._bindCount;
            }

            uint32 elementCount{ 0 };
            elementCount = archive.readCount( kMinElementBytes );
            if ( archive.isError() )
                return false;
            outReflection._listStructuredElement.resize( elementCount );
            for ( ShaderBufferInfo& element : outReflection._listStructuredElement )
            {
                archive >> element._name;
                archive >> element._registerSpace;
                archive >> element._bindPoint;
                archive >> element._totalSize;
                uint32 variableCount{ 0 };
                variableCount = archive.readCount( kMinElementBytes );
                if ( archive.isError() )
                    return false;
                element._listVariable.resize( variableCount );
                for ( ShaderVariableInfo& variable : element._listVariable )
                {
                    if ( readVariableInternal( archive, variable ) == false )
                        return false;
                }
            }

            uint32 inputCount{ 0 };
            inputCount = archive.readCount( kMinElementBytes );
            if ( archive.isError() )
                return false;
            outReflection._listVertexInput.resize( inputCount );
            for ( ShaderVertexInputInfo& input : outReflection._listVertexInput )
            {
                archive >> input._semantic;
                archive >> input._semanticIndex;
                archive >> input._location;
            }

            archive >> outReflection._groupSize._x;
            archive >> outReflection._groupSize._y;
            archive >> outReflection._groupSize._z;
            archive >> outReflection._groupSharedBytes;
            archive >> outReflection._pushConstantBytes;
            return archive.isError() == false;
        }

        /**
         * @brief 매니페스트 바이트를 `outMapEntry` 에 풉니다. @p manifestLabel 은 경고 글의 이름표입니다.
         * @return 형식 · 내용이 맞지 않으면 false 다(그때 `outMapEntry` 는 비어 있다).
         */
        [[nodiscard]] bool parseManifestInternal( const vector<uint8>& bytes, string_view manifestLabel, ShaderReflectionLibrary::EntryMap& outMapEntry )
        {
            const string manifestRelative( manifestLabel );
            outMapEntry.clear();
            Archive archive( bytes.data(), static_cast<uint64>( bytes.size() ) );
            if ( archive.isError() )
                return false;

            // 낡은 매니페스트는 다시 구우면 되는 산출물이라 오류(`Format.HeadRefused`) 대신 경고로 남긴다.
            const expected<void> head = archive.validateFormatHead( kFormat );
            if ( head.has_value() == false )
            {
                SW_LOG_WARNING_ID( "ShaderReflectionLibrary.ReflectionManifestFormatDoes", "The reflection manifest format does not match (%#): %#", head.error(),
                                   manifestRelative.c_str() );
                return false;
            }

            constexpr uint32                               kMinReflectionBytes = sizeof( uint32 ) * 8; // 개수 셋 + 스레드 그룹 셋 + groupshared · 푸시 상수 바이트
            constexpr uint32                               kMinEntryBytes      = sizeof( uint32 ) * 2; // 이름 길이 + 번호
            vector<shared_ptr<const ShaderReflectionData>> listReflection;
            bool                                           bRead           = true;
            const uint32                                   reflectionCount = archive.readCount( kMinReflectionBytes );
            for ( uint32 index = 0; index < reflectionCount && bRead; ++index )
            {
                sw::shared_ptr<ShaderReflectionData> pReflection = sw::make_shared<ShaderReflectionData>();
                bRead                                            = readReflectionInternal( archive, *pReflection );
                listReflection.push_back( std::move( pReflection ) );
            }
            const uint32 entryCount = bRead ? archive.readCount( kMinEntryBytes ) : 0;
            for ( uint32 index = 0; index < entryCount && bRead; ++index )
            {
                string entryKey;
                uint32 reflectionIndex{ 0 };
                archive >> entryKey;
                archive >> reflectionIndex;
                bRead = archive.isError() == false && reflectionIndex < listReflection.size();
                if ( bRead )
                    outMapEntry.emplace( std::move( entryKey ), listReflection[reflectionIndex] );
            }
            if ( bRead == false || archive.isError() )
            {
                SW_LOG_WARNING_ID( "ShaderReflectionLibrary.ReflectionManifestCorrupt", "The reflection manifest is corrupt: %#", manifestRelative.c_str() );
                outMapEntry.clear();
                return false;
            }
            return true;
        }

        /**
         * @brief 리소스 상대 경로의 매니페스트 파일 하나를 읽어 `outMapEntry` 에 채운다.
         * @return 파일이 없거나 형식 · 내용이 맞지 않으면 false 다(그때 `outMapEntry` 는 비어 있다).
         */
        [[nodiscard]] bool readManifestInternal( const AssetID& assetID, ShaderReflectionLibrary::EntryMap& outMapEntry )
        {
            outMapEntry.clear();
            // 매니페스트는 에셋 id 다 — 에셋 입구로 바이트를 읽고 버퍼로 연다(`Archive` 의 파일 입구는 디스크 경로만 받는다).
            vector<uint8> bytes;
            if ( AssetIO::readBinaryAsset( assetID, ByteRange::whole(), bytes ) == false )
                return false;
            return parseManifestInternal( bytes, assetID.str(), outMapEntry );
        }
    } // namespace

    const utf8* ShaderReflectionLibrary::getManifestFileName()
    {
        return "reflection.manifest";
    }

    bool ShaderReflectionLibrary::save( const EntryMap& mapEntry, const AbsolutePath& absFolder )
    {
        if ( absFolder.empty() )
            return false;

        // 항목은 키 순서로 쓴다. 맵은 넣은 순서로 돌므로 그대로 쓰면 같은 항목 집합이라도 쿠커가 요청을 모은 순서에 따라
        // 파일 바이트가 달라진다. 이 파일은 커밋되는 산출물이라, 요청 순서만 바꾼 변경이 매니페스트 넷을 바꿔 놓으면 진짜 변경을 가린다.
        vector<const EntryMap::value_type*> listEntry;
        listEntry.reserve( mapEntry.size() );
        for ( const auto& pair : mapEntry )
        {
            listEntry.push_back( &pair );
        }
        VectorUtil::sort( listEntry, []( const EntryMap::value_type* pLhs, const EntryMap::value_type* pRhs )
        { return pLhs->first < pRhs->first; } );

        // 서로 다른 리플렉션에 처음 나온 차례(키 순서)로 번호를 준다. 같은지는 적히는 바이트로 본다.
        vector<uint32>                                     listEntryIndex;
        vector<vector<uint8>>                              listReflectionBytes;
        unordered_map<const ShaderReflectionData*, uint32> mapIndexByAddress; // 쿠커가 한 벌을 나눠 쓰는 항목은 다시 적어 보지 않는다
        unordered_map<string, uint32>                      mapIndexByBytes;
        listEntryIndex.reserve( listEntry.size() );
        for ( const EntryMap::value_type* pEntry : listEntry )
        {
            const auto [addressIter, bNewAddress] = mapIndexByAddress.emplace( pEntry->second.get(), 0u );
            if ( bNewAddress )
            {
                Archive       reflectionArchive;
                vector<uint8> reflectionBytes;
                writeReflectionInternal( reflectionArchive, *pEntry->second );
                reflectionArchive.writeData( reflectionBytes );
                string bytesKey( reinterpret_cast<const utf8*>( reflectionBytes.data() ), reflectionBytes.size() );
                const auto [bytesIter, bNewBytes] = mapIndexByBytes.emplace( std::move( bytesKey ), static_cast<uint32>( listReflectionBytes.size() ) );
                if ( bNewBytes )
                    listReflectionBytes.push_back( std::move( reflectionBytes ) );
                addressIter->second = bytesIter->second;
            }
            listEntryIndex.push_back( addressIter->second );
        }

        Archive archive;
        archive.writeFormatHead( kFormat );
        archive << static_cast<uint32>( listReflectionBytes.size() );
        for ( const vector<uint8>& reflectionBytes : listReflectionBytes )
        {
            archive.writeBytes( reflectionBytes.data(), reflectionBytes.size() );
        }
        archive << static_cast<uint32>( listEntry.size() );
        for ( size_t entryIndex = 0; entryIndex < listEntry.size(); ++entryIndex )
        {
            archive << string_view( listEntry[entryIndex]->first );
            archive << listEntryIndex[entryIndex];
        }

        vector<uint8> bytes;
        archive.writeData( bytes );
        if ( bytes.empty() )
            return false;

        const AbsolutePath outPath = absFolder.join( getManifestFileName() );
        if ( FileUtil::writeFile( outPath, bytes.data(), bytes.size() ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "ShaderReflectionLibrary.FailedWriteReflectionManifest", "Failed to write the reflection manifest: %#", outPath.c_str() );
            return false;
        }

        SW_LOG_INFO_ID( "ShaderReflectionLibrary.ReflectionManifestEntriesBytes", "Reflection manifest %# (%# entries, %# distinct reflections, %# bytes)", outPath.c_str(),
                        static_cast<uint32>( mapEntry.size() ), static_cast<uint32>( listReflectionBytes.size() ), static_cast<uint32>( bytes.size() ) );
        return true;
    }

    bool ShaderReflectionLibrary::loadManifest( string_view binFolderRelative, EntryMap& outMapEntry )
    {
        const ScopedMemoryTag                    memoryScope{ kMemoryTag };
        StringBuilder<constant::buffer::kMax256> manifestRelative;
        manifestRelative.append( binFolderRelative );
        if ( binFolderRelative.empty() == false && binFolderRelative.back() != '/' )
            manifestRelative.append( '/' );
        manifestRelative.append( getManifestFileName() );
        return readManifestInternal( AssetID{ manifestRelative.view() }, outMapEntry );
    }

    bool ShaderReflectionLibrary::loadManifestFile( const AbsolutePath& absManifestPath, EntryMap& outMapEntry )
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        outMapEntry.clear();
        vector<uint8> bytes;
        if ( FileUtil::readFile( absManifestPath, bytes ).has_value() == false )
            return false;
        return parseManifestInternal( bytes, absManifestPath.str(), outMapEntry );
    }

    bool ShaderReflectionLibrary::tryGet( const ShaderCompileDesc& desc, ShaderReflectionData& outReflection )
    {
        const ScopedMemoryTag                memoryScope{ kMemoryTag };
        const string_view                    ext      = ShaderCooker::getExtensionForFormat( desc._targetFormat );
        const optional<ShaderBinaryLocation> location = ShaderBinaryLocation::make( desc._source, desc._targetFormat );
        if ( location.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ShaderReflectionLibrary.ShaderSourceNotInside", "Shader source is not inside a domain 'shaders' folder: '%#'", desc._source.c_str() );
            return false;
        }
        string binDirRel = location->_binFolder;
        binDirRel += '/';

        // 키는 쿠커가 만든 바이너리 파일 이름 그대로다. 진입점과 퍼뮤테이션 해시가 반영된다.
        const uint64 permutationHash = ShaderCooker::computePermutationHash( desc._listDefine );
        const string key             = ShaderCooker::computeBinaryFileName( desc._source.getStemLower(), desc._stage,
                                                                            desc._entryPoint, permutationHash, ext );

        // 매니페스트는 셰이더 서브시스템이 든다 — 엔진 서비스가 없으면 멈춘다(쿠킹본 정책은 엔진 안에서만 돈다).
        ShaderReflectionManifestCache&                            manifests = engine::getSubsystem<ShaderCacheSubsystem>().getReflectionManifests();
        const ScopedDeferredLog                                   deferredLog;
        ScopedLock<mutex>                                         lock{ manifests._mutex };
        unordered_map<string, ShaderReflectionLibrary::EntryMap>& mapManifest = manifests._mapManifest;

        auto manifestIter = mapManifest.find( binDirRel );
        if ( manifestIter == mapManifest.end() )
        {
            // 없거나 망가진 파일도 빈 채로 캐시한다 — 매번 다시 열지 않는다.
            EntryMap                                 loaded;
            StringBuilder<constant::buffer::kMax256> manifestRelative;
            manifestRelative.appendFormat( "%#%#", binDirRel, getManifestFileName() );
            if ( readManifestInternal( AssetID{ manifestRelative.view() }, loaded ) == false )
                loaded.clear();
            manifestIter = mapManifest.emplace( binDirRel, std::move( loaded ) ).first;
        }

        const auto entryIter = manifestIter->second.find( key );
        if ( entryIter == manifestIter->second.end() )
            return false;

        outReflection = *entryIter->second;
        return true;
    }

    void ShaderReflectionLibrary::clearCache()
    {
        // 재컴파일 · 쿠킹이 낡은 매니페스트를 버린다. 종료 때의 반납은 캐시를 든 셰이더 서브시스템이 한다.
        engine::getSubsystem<ShaderCacheSubsystem>().getReflectionManifests().clear();
    }

    uint32 ShaderReflectionLibrary::getCacheGeneration()
    {
        return engine::getSubsystem<ShaderCacheSubsystem>().getReflectionManifests().getGeneration();
    }
} // namespace sw

namespace sw
{
    void ShaderReflectionManifestCache::clear()
    {
        ScopedLock<mutex> lock{ _mutex };
        _mapManifest = unordered_map<string, ShaderReflectionLibrary::EntryMap>{};
        _generation.fetch_add( 1u, std::memory_order_acq_rel );
    }
} // namespace sw
