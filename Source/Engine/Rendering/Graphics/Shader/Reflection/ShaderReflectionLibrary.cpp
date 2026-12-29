#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionLibrary.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"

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
            if ( scalar >= static_cast<uint8>( ShaderScalarType::Count ) || bEmptyShape )
                return false;
            outVariable._scalar = static_cast<ShaderScalarType>( scalar );
            return true;
        }

        /** @brief 버퍼 블록 목록(상수 버퍼 · 구조 버퍼 원소)을 씁니다. 두 목록이 같은 형식이라 칸을 더하면 여기와 `readBufferListInternal` 만 고친다. */
        void writeBufferListInternal( Archive& archive, const vector<ShaderBufferInfo>& listBuffer )
        {
            archive << static_cast<uint32>( listBuffer.size() );
            for ( const ShaderBufferInfo& buffer : listBuffer )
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
        }

        /** @brief `writeBufferListInternal` 이 쓴 목록을 읽습니다. @p minElementBytes 는 개수 검사(`Archive::readCount`)의 원소 최소 바이트입니다. */
        [[nodiscard]] bool readBufferListInternal( Archive& archive, uint32 minElementBytes, vector<ShaderBufferInfo>& outListBuffer )
        {
            const uint32 bufferCount = archive.readCount( minElementBytes );
            if ( archive.isError() )
                return false;
            outListBuffer.resize( bufferCount );
            for ( ShaderBufferInfo& buffer : outListBuffer )
            {
                archive >> buffer._name;
                archive >> buffer._registerSpace;
                archive >> buffer._bindPoint;
                archive >> buffer._totalSize;
                const uint32 variableCount = archive.readCount( minElementBytes );
                if ( archive.isError() )
                    return false;
                buffer._listVariable.resize( variableCount );
                for ( ShaderVariableInfo& variable : buffer._listVariable )
                {
                    if ( readVariableInternal( archive, variable ) == false )
                        return false;
                }
            }
            return true;
        }

        void writeReflectionInternal( Archive& archive, const ShaderReflectionData& reflection )
        {
            writeBufferListInternal( archive, reflection._listConstantBuffer );

            archive << static_cast<uint32>( reflection._listResource.size() );
            for ( const ShaderReflectionData::ReflectedBinding& resource : reflection._listResource )
            {
                archive << string_view( resource._name );
                archive << static_cast<uint8>( resource._type );
                archive << resource._registerSpace;
                archive << resource._bindPoint;
                archive << resource._bindCount;
            }

            writeBufferListInternal( archive, reflection._listStructuredElement );
            archive << static_cast<uint32>( reflection._listVertexInput.size() );
            for ( const ShaderReflectionData::VertexInputInfo& input : reflection._listVertexInput )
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

            if ( readBufferListInternal( archive, kMinElementBytes, outReflection._listConstantBuffer ) == false )
                return false;

            const uint32 resourceCount = archive.readCount( kMinElementBytes );
            if ( archive.isError() )
                return false;

            outReflection._listResource.resize( resourceCount );
            for ( ShaderReflectionData::ReflectedBinding& resource : outReflection._listResource )
            {
                archive >> resource._name;
                uint8 type{ 0 };
                archive >> type;
                if ( type >= static_cast<uint8>( ShaderBindingType::Count ) )
                    return false; // 모르는 종류 — 읽기 실패로 센다(조용히 Unknown 으로 두지 않는다)
                resource._type = static_cast<ShaderBindingType>( type );
                archive >> resource._registerSpace;
                archive >> resource._bindPoint;
                archive >> resource._bindCount;
            }

            if ( readBufferListInternal( archive, kMinElementBytes, outReflection._listStructuredElement ) == false )
                return false;

            const uint32 inputCount = archive.readCount( kMinElementBytes );
            if ( archive.isError() )
                return false;
            outReflection._listVertexInput.resize( inputCount );
            for ( ShaderReflectionData::VertexInputInfo& input : outReflection._listVertexInput )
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
            const expected<void> head = archive.validateFormatHeader( kFormat );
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

        /** @brief 매니페스트 @p mapEntry 를 바이트로 씁니다(`save` · `filterManifest` 가 함께 쓴다). 서로 다른 리플렉션의 수를 돌려준다. */
        uint32 makeManifestBytesInternal( const ShaderReflectionLibrary::EntryMap& mapEntry, vector<uint8>& outBytes )
        {
            using EntryMap = ShaderReflectionLibrary::EntryMap;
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
            archive.writeFormatHeader( kFormat );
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
            archive.writeData( outBytes );
            return static_cast<uint32>( listReflectionBytes.size() );
        }

        /// @brief DLC 가 더하는 매니페스트 이름의 머리와 꼬리입니다(`ShaderReflectionLibrary::makeDLCManifestFileName`). 바탕 이름(`getManifestFileName`)과 같은 머리 · 꼬리다.
        constexpr string_view kExtensionNamePrefix = "reflection.";
        constexpr string_view kExtensionNameSuffix = ".manifest";

        /**
         * @brief RHI 폴더 @p binFolder 에 붙은 팩(DLC)이 더한 매니페스트(`ShaderReflectionLibrary::makeDLCManifestFileName`)를 @p inoutMapEntry 에 합칩니다. 이미 있는 키는 덮지 않는다.
         * @details 폴더는 그 매니페스트를 처음 읽을 때 한 번만 훑는다. 쿠킹본 폴더가 없는 소스 실행은 합칠 것이 없다.
         */
        void mergeDLCManifestsInternal( const string& binFolder, ShaderReflectionLibrary::EntryMap& inoutMapEntry )
        {
            vector<AssetID> listManifestID;
            if ( AssetIO::collectAssets( AssetID{ binFolder }, kExtensionNameSuffix, listManifestID ) != ReadResult::Read )
                return;
            for ( const AssetID& manifestID : listManifestID )
            {
                if ( ShaderReflectionLibrary::isDLCManifestFileName( PathUtil::getFileNamePart( manifestID.view() ) ) == false )
                    continue;
                ShaderReflectionLibrary::EntryMap extension;
                if ( readManifestInternal( manifestID, extension ) == false )
                    continue; // 형식 · 내용이 틀린 까닭은 읽기가 남겼다
                for ( auto& [key, pReflection] : extension )
                {
                    inoutMapEntry.try_emplace( key, std::move( pReflection ) );
                }
            }
        }
    } // namespace

    const utf8* ShaderReflectionLibrary::getManifestFileName()
    {
        return "reflection.manifest";
    }

    string ShaderReflectionLibrary::makeDLCManifestFileName( string_view dlcStem )
    {
        string name{ kExtensionNamePrefix };
        name.append( dlcStem ).append( kExtensionNameSuffix );
        return name;
    }

    bool ShaderReflectionLibrary::isDLCManifestFileName( string_view fileName )
    {
        // 바탕 이름(`reflection.manifest`)은 머리와 꼬리가 `.` 하나를 함께 써 둘의 합보다 짧다 — 줄기가 있는 이름만 맞는다.
        const bool bNamed = StringUtil::startsWith( fileName, kExtensionNamePrefix ) && StringUtil::endsWith( fileName, kExtensionNameSuffix );
        return bNamed && fileName.size() > kExtensionNamePrefix.size() + kExtensionNameSuffix.size();
    }

    bool ShaderReflectionLibrary::filterManifest( const vector<uint8>& bytes, const vector<string>& listKey, KeyFilter filter, string_view label, vector<uint8>& outBytes )
    {
        EntryMap mapAll;
        if ( parseManifestInternal( bytes, label, mapAll ) == false )
            return false;
        EntryMap mapChosen;
        for ( const auto& [key, pReflection] : mapAll )
        {
            if ( VectorUtil::contains( listKey, key ) == ( filter == KeyFilter::Keep ) )
                mapChosen.emplace( key, pReflection );
        }
        outBytes.clear();
        (void)makeManifestBytesInternal( mapChosen, outBytes );
        return outBytes.empty() == false;
    }

    bool ShaderReflectionLibrary::save( const EntryMap& mapEntry, const AbsolutePath& absFolder )
    {
        if ( absFolder.empty() )
            return false;

        vector<uint8> bytes;
        const uint32  reflectionCount = makeManifestBytesInternal( mapEntry, bytes );
        if ( bytes.empty() )
            return false;

        const AbsolutePath outPath = absFolder.join( getManifestFileName() );
        if ( FileUtil::writeFile( outPath, bytes ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "ShaderReflectionLibrary.FailedWriteReflectionManifest", "Failed to write the reflection manifest: %#", outPath.c_str() );
            return false;
        }

        SW_LOG_INFO_ID( "ShaderReflectionLibrary.ReflectionManifestEntriesBytes", "Reflection manifest %# (%# entries, %# distinct reflections, %# bytes)", outPath.c_str(),
                        static_cast<uint32>( mapEntry.size() ), reflectionCount, static_cast<uint32>( bytes.size() ) );
        return true;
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

    shared_ptr<const ShaderReflectionData> ShaderReflectionManifestCache::tryGet( const ShaderCompileDesc& desc )
    {
        const ScopedMemoryTag                memoryScope{ ShaderReflectionLibrary::kMemoryTag };
        const optional<ShaderBinaryLocation> location = ShaderBinaryLocation::make( desc._source, desc._targetFormat );
        if ( location.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ShaderReflectionLibrary.ShaderSourceNotInside", "Shader source is not inside a domain 'shaders' folder: '%#'", desc._source.c_str() );
            return nullptr;
        }
        const string& binDirRel = location->_binFolder;

        // 키는 쿠커가 만든 바이너리 파일 이름 그대로다. 진입점과 퍼뮤테이션 해시가 반영된다.
        const string key = ShaderCooker::computeBinaryFileName( desc );

        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _mutex };
        auto                    manifestIter = _mapManifest.find( binDirRel );
        if ( manifestIter == _mapManifest.end() )
        {
            // 없거나 망가진 파일도 빈 채로 캐시한다 — 매번 다시 열지 않는다.
            ShaderReflectionLibrary::EntryMap loaded;
            const string                      manifestRelative = PathUtil::joinPath( binDirRel, ShaderReflectionLibrary::getManifestFileName() );
            if ( readManifestInternal( AssetID{ manifestRelative }, loaded ) == false )
                loaded.clear();
            mergeDLCManifestsInternal( binDirRel, loaded ); // 산 DLC 가 본편 셰이더에 더한 변형
            manifestIter = _mapManifest.emplace( binDirRel, std::move( loaded ) ).first;
        }

        // 매니페스트가 든 한 벌을 나눠 준다 — 머티리얼마다 리플렉션(버퍼 · 변수 목록)을 통째로 베끼던 것이 쿠킹본 실행의 Material.Upload 비용이었다.
        const auto entryIter = manifestIter->second.find( key );
        if ( entryIter == manifestIter->second.end() )
            return nullptr;
        return entryIter->second;
    }

    void ShaderReflectionManifestCache::clear()
    {
        ScopedLock<mutex> lock{ _mutex };
        _mapManifest = unordered_map<string, ShaderReflectionLibrary::EntryMap>{};
        _generation.fetch_add( 1u, std::memory_order_acq_rel );
    }
} // namespace sw
