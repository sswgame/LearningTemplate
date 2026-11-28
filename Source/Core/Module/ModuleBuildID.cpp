#include "pch.h"

#include "Core/Module/ModuleBuildID.h"

#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Foundation/CharUtil.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/PlatformOSHeaders.h"
#include "Core/Hash/HashUtil.h"
#include "Core/Module/ModuleLibraryUtil.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include <algorithm>

#if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
    #include <link.h>
#endif

namespace sw
{
    namespace
    {
        struct ModuleBuildIDInternal
        {
            static void appendHex( StringBuilder<constant::buffer::kMax256>& text, const uint8* pBytes, size_t count, bool bUpper )
            {
                text.append( HexUtil::encodeBytes( pBytes, count, bUpper ? HexCase::Upper : HexCase::Lower ) );
            }

#if defined( SW_PLATFORM_WINDOWS )
            /** @brief CodeView 7(RSDS) 레코드 — 링커가 PE 디버그 디렉터리에 적는다(`/DEBUG`). */
            struct CodeViewRecord
            {
                DWORD  _signature; ///< 'RSDS'
                ::GUID _guid;
                DWORD  _age;
                utf8   _arrPDBPath[1];
            };

            static constexpr DWORD kRsdsSignature = ByteOrderCodec::makeFourCC( "RSDS" );
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
            struct BuildIDQuery
            {
                uintptr_t     _address{ 0 };
                ModuleBuildID _result{};
                bool          _bMain{ false };
                bool          _bFound{ false };
            };

            /** @brief 라이브러리가 주소를 담는가(첫 라이브러리인 실행 파일을 찾을 때는 늘 참). */
            static bool containsAddress( const dl_phdr_info* pInfo, uintptr_t address )
            {
                for ( uint16 headerIndex = 0; headerIndex < pInfo->dlpi_phnum; ++headerIndex )
                {
                    const ElfW( Phdr ) & header = pInfo->dlpi_phdr[headerIndex];
                    if ( header.p_type != PT_LOAD )
                        continue;
                    const uintptr_t begin = pInfo->dlpi_addr + header.p_vaddr;
                    if ( begin <= address && address < begin + header.p_memsz )
                        return true;
                }
                return false;
            }

            static int32 visitLibrary( dl_phdr_info* pInfo, size_t, void* pContext )
            {
                BuildIDQuery* pQuery = static_cast<BuildIDQuery*>( pContext );
                if ( pQuery->_bMain == false && containsAddress( pInfo, pQuery->_address ) == false )
                    return 0;
                pQuery->_bFound             = true;
                pQuery->_result._modulePath = ( pInfo->dlpi_name != nullptr && pInfo->dlpi_name[0] != '\0' ) ? pInfo->dlpi_name : FileUtil::getExecutablePath().str();
                for ( uint16 headerIndex = 0; headerIndex < pInfo->dlpi_phnum; ++headerIndex )
                {
                    const ElfW( Phdr ) & header = pInfo->dlpi_phdr[headerIndex];
                    if ( header.p_type != PT_NOTE )
                        continue;
                    const uint8* pCursor = reinterpret_cast<const uint8*>( pInfo->dlpi_addr + header.p_vaddr );
                    const uint8* pEnd    = pCursor + header.p_memsz;
                    while ( pCursor + sizeof( ElfW( Nhdr ) ) <= pEnd )
                    {
                        const ElfW( Nhdr )* pNote         = reinterpret_cast<const ElfW( Nhdr )*>( pCursor );
                        const size_t nameSize             = ( pNote->n_namesz + 3u ) & ~size_t( 3 );
                        const size_t descSize             = ( pNote->n_descsz + 3u ) & ~size_t( 3 );
                        const uint8* pName                = pCursor + sizeof( ElfW( Nhdr ) );
                        const uint8* pDesc                = pName + nameSize;
                        const bool   bGnu                 = pNote->n_namesz == 4 && StringUtil::equals( string_view( reinterpret_cast<const utf8*>( pName ), 3 ), "GNU" );
                        const bool   bValidGnuBuildIDNote = pNote->n_type == NT_GNU_BUILD_ID && bGnu && pDesc + pNote->n_descsz <= pEnd;
                        if ( bValidGnuBuildIDNote )
                        {
                            StringBuilder<constant::buffer::kMax256> text;
                            appendHex( text, pDesc, pNote->n_descsz, false );
                            pQuery->_result._id = text.c_str();
                            return 1;
                        }
                        pCursor = pDesc + descSize;
                    }
                }
                return 1;
            }
#elif defined( SW_PLATFORM_WEB )
            // wasm 모듈에는 읽을 ELF 노트가 없다.
#else
    #error "Unsupported platform"
#endif
        };
    } // namespace
} // namespace sw

namespace sw
{
    ModuleBuildID ModuleBuildID::find( const void* pAddressInside )
    {
        using Internal = ModuleBuildIDInternal;
        ModuleBuildID result;
#if defined( SW_PLATFORM_WINDOWS )
        HMODULE hModule = nullptr;
        if ( pAddressInside == nullptr )
            hModule = GetModuleHandleW( nullptr );
        else if ( GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>( pAddressInside ),
                                      &hModule ) == FALSE )
            return result;
        if ( hModule == nullptr )
            return result;
        // 버퍼가 모자라면 GetModuleFileNameW 는 잘라서 버퍼 크기를 돌려준다 - 다 담길 때까지 키운다(긴 경로 작업 트리의 모듈 경로가 잘려 다른 파일을 가리켰다).
        wstring modulePath( constant::file::kMaxPathSize, L' ' );
        while ( modulePath.size() <= constant::file::kMaxExtendedPathSize )
        {
            const DWORD written = GetModuleFileNameW( hModule, modulePath.data(), static_cast<DWORD>( modulePath.size() ) );
            if ( written == 0 )
                break;
            if ( written < modulePath.size() )
            {
                modulePath.resize( written );
                result._modulePath = StringUtil::utf16ToUTF8( modulePath.c_str() );
                break;
            }
            modulePath.resize( modulePath.size() * 2 );
        }
        const uint8*            pBase = reinterpret_cast<const uint8*>( hModule );
        const IMAGE_NT_HEADERS* pNt   = static_cast<const IMAGE_NT_HEADERS*>( ModuleLibraryUtil::findImageNtHeaders( pBase ) );
        if ( pNt == nullptr )
            return result;
        const IMAGE_DATA_DIRECTORY&  directory  = pNt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
        const uint32                 entryCount = directory.Size / static_cast<uint32>( sizeof( IMAGE_DEBUG_DIRECTORY ) );
        const IMAGE_DEBUG_DIRECTORY* pEntry     = reinterpret_cast<const IMAGE_DEBUG_DIRECTORY*>( pBase + directory.VirtualAddress );
        for ( uint32 entryIndex = 0; directory.VirtualAddress != 0 && entryIndex < entryCount; ++entryIndex )
        {
            if ( pEntry[entryIndex].Type != IMAGE_DEBUG_TYPE_CODEVIEW || pEntry[entryIndex].AddressOfRawData == 0 )
                continue;
            const Internal::CodeViewRecord* pRecord = reinterpret_cast<const Internal::CodeViewRecord*>( pBase + pEntry[entryIndex].AddressOfRawData );
            if ( pRecord->_signature != Internal::kRsdsSignature )
                continue;
            // symstore 의 열쇠: GUID 를 Data1 · Data2 · Data3 은 수로, Data4 는 바이트로 대문자 16진 32 자리 + age 16진.
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( "%#%#%#", Fmt( static_cast<uint32>( pRecord->_guid.Data1 ), Format().hexUpper().width( 8 ).zeroPad() ),
                               Fmt( static_cast<uint32>( pRecord->_guid.Data2 ), Format().hexUpper().width( 4 ).zeroPad() ),
                               Fmt( static_cast<uint32>( pRecord->_guid.Data3 ), Format().hexUpper().width( 4 ).zeroPad() ) );
            Internal::appendHex( text, pRecord->_guid.Data4, sizeof( pRecord->_guid.Data4 ), true );
            text.appendFormat( "%#", Fmt( static_cast<uint32>( pRecord->_age ), Format().hexUpper() ) );
            result._id        = text.c_str();
            result._debugFile = pRecord->_arrPDBPath;
            break;
        }
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        Internal::BuildIDQuery query{};
        query._address = reinterpret_cast<uintptr_t>( pAddressInside );
        query._bMain   = pAddressInside == nullptr;
        dl_iterate_phdr( &Internal::visitLibrary, &query );
        if ( query._bFound )
            result = query._result;
#elif defined( SW_PLATFORM_WEB )
        (void)pAddressInside; // wasm 모듈에는 ELF build-id 가 없다 — 빈 결과다(심볼은 -gseparate-dwarf 파일 이름으로 찾는다)
#else
    #error "Unsupported platform"
#endif
        return result;
    }

    optional<uint64> ModuleBuildID::foldBuildID( const vector<const void*>& listImageAddress )
    {
        vector<string> listKey;
        listKey.reserve( listImageAddress.size() + 2 );
        listKey.push_back( find( nullptr )._id );
        listKey.push_back( find( reinterpret_cast<const void*>( &ModuleBuildID::find ) )._id );
        for ( const void* const pAddress : listImageAddress )
        {
            listKey.push_back( find( pAddress )._id );
        }
        // 모듈 표는 해시 맵이라 차례가 실행마다 다를 수 있다. 열쇠로 정렬하고 겹친 것을 지운다(빈 열쇠가 있으면 맨 앞에 온다).
        std::sort( listKey.begin(), listKey.end() );
        listKey.erase( std::unique( listKey.begin(), listKey.end() ), listKey.end() );
        if ( listKey.front().empty() )
            return nullopt;
        uint64 hash = HashUtil::kFNVOffset64;
        for ( const string& key : listKey )
        {
            hash = HashUtil::computeStringHash64( key, false, hash );
        }
        return hash;
    }
} // namespace sw
