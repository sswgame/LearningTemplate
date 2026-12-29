// ModuleLibraryPatchTest — 섀도 복사본의 바이트 읽기 · 고치기(nogpu). 합성 ELF64 · PE32+ 를 손으로 지어 넣는다(실제 라이브러리 파일을 읽지 않는다).
// 잘린 파일은 길이마다 넣어 본다 — 읽기는 모두 `readAt` 의 범위 검사를 지나야 하고, 고치기는 온전히 읽은 표에서만 일어나야 한다.
#include "pch.h"

#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Module/HotReload/ModuleLibraryPatch.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestModuleLibraryPatch )

using namespace sw;

namespace
{
    /** @brief @p bytes 의 @p offset 에 @p value 를 호스트 바이트 순서(리틀 엔디언)로 씁니다. */
    template <typename T>
    void writeAt( vector<uint8>& bytes, size_t offset, T value )
    {
        Memory::copy( bytes.data() + offset, &value, sizeof( T ) );
    }

    /** @brief @p bytes 끝에 @p text 를 붙입니다(NUL 은 붙이지 않는다). */
    void appendText( vector<uint8>& bytes, string_view text )
    {
        for ( const utf8 character : text )
        {
            bytes.push_back( static_cast<uint8>( character ) );
        }
    }

    /** @brief @p bytes 끝에 NUL 로 끝나는 @p text 를 붙이고 그 시작 위치를 돌려줍니다. */
    size_t appendCString( vector<uint8>& bytes, string_view text )
    {
        const size_t begin = bytes.size();
        appendText( bytes, text );
        bytes.push_back( 0 );
        return begin;
    }

    /** @brief @p bytes 의 앞 @p length 바이트입니다. */
    vector<uint8> cutTo( const vector<uint8>& bytes, size_t length )
    {
        return vector<uint8>( bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>( length ) );
    }

    /**
     * @brief 최소 ELF64(리틀 엔디언)입니다 — 머리 64 B, PT_LOAD · PT_DYNAMIC 프로그램 머리, 동적 섹션, 문자열 표 순서다.
     * @details 문자열 표가 파일 끝이라 어디를 잘라도 표가 온전하지 않다. PT_LOAD 의 가상 주소는 파일 위치와 다르게 둬 주소 → 위치 변환을 태운다.
     */
    struct ElfImage
    {
        static constexpr size_t kHeaderSize        = 64;
        static constexpr size_t kProgramHeaderSize = 56;
        static constexpr size_t kDynamicOffset     = kHeaderSize + 2 * kProgramHeaderSize;
        static constexpr size_t kDynamicEntrySize  = 16;
        static constexpr uint64 kLoadAddress       = 0x1000;
        static constexpr int64  kTagStringTable    = 5;  ///< DT_STRTAB
        static constexpr int64  kTagStringSize     = 10; ///< DT_STRSZ

        /** @brief @p soname(비면 DT_SONAME 을 두지 않는다)과 DT_NEEDED 이름들 @p listNeeded 를 가진 라이브러리 바이트입니다. */
        static vector<uint8> make( string_view soname, const vector<string_view>& listNeeded )
        {
            vector<uint8> strings;
            strings.push_back( 0 ); // 인덱스 0 은 빈 글
            const size_t   sonameIndex = soname.empty() ? 0 : appendCString( strings, soname );
            vector<size_t> listNeededIndex;
            for ( const string_view needed : listNeeded )
            {
                listNeededIndex.push_back( appendCString( strings, needed ) );
            }

            const size_t  entryCount   = 2 + ( soname.empty() ? 0 : 1 ) + listNeeded.size() + 1; // STRTAB · STRSZ · SONAME · NEEDED… · NULL
            const size_t  dynamicSize  = entryCount * kDynamicEntrySize;
            const size_t  stringOffset = kDynamicOffset + dynamicSize;
            vector<uint8> bytes( stringOffset, uint8( 0 ) );
            bytes[0] = 0x7F;
            bytes[1] = 'E';
            bytes[2] = 'L';
            bytes[3] = 'F';
            bytes[4] = 2;                                                      // ELFCLASS64
            bytes[5] = 1;                                                      // ELFDATA2LSB
            writeAt( bytes, 0x20, static_cast<uint64>( kHeaderSize ) );        // e_phoff
            writeAt( bytes, 0x36, static_cast<uint16>( kProgramHeaderSize ) ); // e_phentsize
            writeAt( bytes, 0x38, static_cast<uint16>( 2 ) );                  // e_phnum

            const size_t loadHeader = kHeaderSize;
            writeAt( bytes, loadHeader, static_cast<uint32>( 1 ) );                                  // PT_LOAD
            writeAt( bytes, loadHeader + 8, static_cast<uint64>( 0 ) );                              // p_offset
            writeAt( bytes, loadHeader + 16, kLoadAddress );                                         // p_vaddr
            writeAt( bytes, loadHeader + 32, static_cast<uint64>( stringOffset + strings.size() ) ); // p_filesz
            const size_t dynamicHeader = kHeaderSize + kProgramHeaderSize;
            writeAt( bytes, dynamicHeader, static_cast<uint32>( 2 ) );                  // PT_DYNAMIC
            writeAt( bytes, dynamicHeader + 8, static_cast<uint64>( kDynamicOffset ) ); // p_offset
            writeAt( bytes, dynamicHeader + 32, static_cast<uint64>( dynamicSize ) );   // p_filesz

            size_t entry = kDynamicOffset;
            writeEntry( bytes, entry, kTagStringTable, kLoadAddress + stringOffset );
            writeEntry( bytes, entry, kTagStringSize, strings.size() );
            if ( soname.empty() == false )
                writeEntry( bytes, entry, ModuleLibraryPatch::kTagSoname, sonameIndex );
            for ( const size_t neededIndex : listNeededIndex )
            {
                writeEntry( bytes, entry, ModuleLibraryPatch::kTagNeeded, neededIndex );
            }
            // 마지막 항목(DT_NULL)은 0 으로 채운 그대로다.
            bytes.insert( bytes.end(), strings.begin(), strings.end() );
            return bytes;
        }

    private:
        /** @brief 동적 항목 하나(태그 · 값)를 @p inoutEntry 위치에 쓰고 다음 항목으로 옮깁니다. */
        static void writeEntry( vector<uint8>& bytes, size_t& inoutEntry, int64 tag, uint64 value )
        {
            writeAt( bytes, inoutEntry, tag );
            writeAt( bytes, inoutEntry + 8, value );
            inoutEntry += kDynamicEntrySize;
        }
    };

    /**
     * @brief 최소 PE32+ 입니다 — DOS 머리, PE 서명 · COFF 머리, 선택 머리(디렉터리 16 개), 섹션 하나. 섹션에는 일반 import 표, 지연 import 표, 이름 문자열 순서로 든다.
     * @details 이름 문자열이 파일 끝이라 어디를 잘라도 마지막 이름이 온전하지 않다.
     */
    struct PeImage
    {
        static constexpr uint32 kPeOffset           = 0x40;
        static constexpr uint32 kOptionalHeader     = kPeOffset + 24;        ///< 서명 4 + COFF 머리 20 뒤
        static constexpr uint16 kOptionalHeaderSize = 240;                   ///< PE32+ 머리 112 + 디렉터리 16 × 8
        static constexpr uint32 kDataTableBegin     = kOptionalHeader + 112; ///< DataDirectory[0]
        static constexpr uint32 kSectionTable       = kOptionalHeader + kOptionalHeaderSize;
        static constexpr uint32 kRawOffset          = 0x200;
        static constexpr uint32 kSectionRva         = 0x1000;
        static constexpr uint32 kImportDescriptor   = 20;     ///< IMAGE_IMPORT_DESCRIPTOR
        static constexpr uint32 kDelayDescriptor    = 32;     ///< IMAGE_DELAYLOAD_DESCRIPTOR
        static constexpr uint32 kImportTableIndex   = 1;      ///< IMAGE_DIRECTORY_ENTRY_IMPORT
        static constexpr uint32 kDelayTableIndex    = 13;     ///< IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT
        static constexpr uint32 kFirstThunkRva      = 0x2000; ///< 0 이 아니기만 하면 된다(읽지 않는다)

        /** @brief 일반 import 이름 @p listLoadName 과 지연 import 이름 @p listDelayName 을 가진 라이브러리 바이트입니다. 빈 목록의 표는 두지 않는다(디렉터리 RVA 0). */
        static vector<uint8> make( const vector<string_view>& listLoadName, const vector<string_view>& listDelayName )
        {
            const uint32 loadTableSize  = listLoadName.empty() ? 0 : static_cast<uint32>( listLoadName.size() + 1 ) * kImportDescriptor; // 끝은 0 으로 찬 서술자
            const uint32 delayTableSize = listDelayName.empty() ? 0 : static_cast<uint32>( listDelayName.size() + 1 ) * kDelayDescriptor;
            const uint32 stringBegin    = loadTableSize + delayTableSize; // 섹션 안 위치

            vector<uint8> bytes( kRawOffset + stringBegin, uint8( 0 ) );
            for ( size_t index = 0; index < listLoadName.size(); ++index )
            {
                const uint32 descriptor = kRawOffset + static_cast<uint32>( index ) * kImportDescriptor;
                const uint32 nameRva    = kSectionRva + static_cast<uint32>( appendCString( bytes, listLoadName[index] ) - kRawOffset );
                writeAt( bytes, descriptor + 12, nameRva );        // Name
                writeAt( bytes, descriptor + 16, kFirstThunkRva ); // FirstThunk
            }
            for ( size_t index = 0; index < listDelayName.size(); ++index )
            {
                const uint32 descriptor = kRawOffset + loadTableSize + static_cast<uint32>( index ) * kDelayDescriptor;
                const uint32 nameRva    = kSectionRva + static_cast<uint32>( appendCString( bytes, listDelayName[index] ) - kRawOffset );
                writeAt( bytes, descriptor + 4, nameRva ); // DllNameRVA
            }
            const uint32 rawSize = static_cast<uint32>( bytes.size() ) - kRawOffset;

            bytes[0] = 'M';
            bytes[1] = 'Z';
            writeAt( bytes, 0x3C, kPeOffset );                                  // e_lfanew
            writeAt( bytes, kPeOffset, static_cast<uint32>( 0x4550 ) );         // "PE\0\0"
            writeAt( bytes, kPeOffset + 6, static_cast<uint16>( 1 ) );          // NumberOfSections
            writeAt( bytes, kPeOffset + 20, kOptionalHeaderSize );              // SizeOfOptionalHeader
            writeAt( bytes, kOptionalHeader, static_cast<uint16>( 0x20B ) );    // PE32+
            writeAt( bytes, kOptionalHeader + 108, static_cast<uint32>( 16 ) ); // NumberOfRvaAndSizes
            if ( listLoadName.empty() == false )
                writeAt( bytes, kDataTableBegin + kImportTableIndex * 8, kSectionRva );
            if ( listDelayName.empty() == false )
                writeAt( bytes, kDataTableBegin + kDelayTableIndex * 8, kSectionRva + loadTableSize );
            writeAt( bytes, kSectionTable + 8, rawSize );      // VirtualSize
            writeAt( bytes, kSectionTable + 12, kSectionRva ); // VirtualAddress
            writeAt( bytes, kSectionTable + 16, rawSize );     // SizeOfRawData
            writeAt( bytes, kSectionTable + 20, kRawOffset );  // PointerToRawData
            return bytes;
        }
    };

    /** @brief 엔진 ABI 다이제스트의 16진 40 글자 견본입니다. */
    constexpr const utf8* kDigestDigits = "0123456789abcdef0123456789abcdef01234567";
} // namespace

/** @brief [ModuleLibraryPatchTest] SONAME 을 읽고, 동적 문자열은 태그가 맞고 길이가 같을 때만 제자리로 바꾼다 */
SW_TEST_CASE( ModuleLibraryPatchTest, ElfSonameAndNeededStrings )
{
    vector<uint8> bytes = ElfImage::make( "libSWGame.so", { "libEngine.so", "libGameFramework.so", "libEngine.so" } );
    string        soname;
    SW_REQUIRE_TRUE( ModuleLibraryPatch::readSoname( bytes, soname ) );
    SW_EXPECT_EQUAL( string( "libSWGame.so" ), soname );

    const vector<uint8> original = bytes;
    SW_EXPECT_EQUAL( uint32( 0 ), ModuleLibraryPatch::replaceDynamicString( bytes, ModuleLibraryPatch::kTagNeeded, "libEngine.so", "libEngine2.so" ) ); // 길이가 다르다
    SW_EXPECT_EQUAL( uint32( 0 ), ModuleLibraryPatch::replaceDynamicString( bytes, ModuleLibraryPatch::kTagNeeded, "libAbsent.so", "libAbsen0.so" ) );  // 없는 이름
    SW_EXPECT_EQUAL( uint32( 0 ), ModuleLibraryPatch::replaceDynamicString( bytes, ModuleLibraryPatch::kTagNeeded, "libSWGame.so", "libSW0003.so" ) );  // SONAME 은 NEEDED 가 아니다
    SW_EXPECT_EQUAL( uint32( 0 ), ModuleLibraryPatch::replaceDynamicString( bytes, ModuleLibraryPatch::kTagNeeded, "", "" ) );
    SW_EXPECT_TRUE( bytes == original );

    SW_EXPECT_EQUAL( uint32( 2 ), ModuleLibraryPatch::replaceDynamicString( bytes, ModuleLibraryPatch::kTagNeeded, "libEngine.so", "libEn0003.so" ) ); // 같은 이름의 항목 둘
    SW_EXPECT_EQUAL( uint32( 0 ), ModuleLibraryPatch::replaceDynamicString( bytes, ModuleLibraryPatch::kTagNeeded, "libEngine.so", "libEn0003.so" ) ); // 이미 바뀌었다
    SW_EXPECT_EQUAL( bytes.size(), original.size() );
    SW_EXPECT_EQUAL( uint32( 1 ), ModuleLibraryPatch::replaceDynamicString( bytes, ModuleLibraryPatch::kTagSoname, "libSWGame.so", "libSW0003.so" ) );
    SW_REQUIRE_TRUE( ModuleLibraryPatch::readSoname( bytes, soname ) );
    SW_EXPECT_EQUAL( string( "libSW0003.so" ), soname );
}

/** @brief [ModuleLibraryPatchTest] ELF64 LE 가 아니거나 SONAME 이 없으면 읽지도 바꾸지도 않는다 */
SW_TEST_CASE( ModuleLibraryPatchTest, ElfOfAnotherShapeIsRejected )
{
    string        soname;
    vector<uint8> elf32 = ElfImage::make( "libSWGame.so", { "libEngine.so" } );
    elf32[4]            = 1; // ELFCLASS32
    SW_EXPECT_FALSE( ModuleLibraryPatch::readSoname( elf32, soname ) );
    SW_EXPECT_EQUAL( uint32( 0 ), ModuleLibraryPatch::replaceDynamicString( elf32, ModuleLibraryPatch::kTagNeeded, "libEngine.so", "libEn0003.so" ) );

    vector<uint8> bigEndian = ElfImage::make( "libSWGame.so", { "libEngine.so" } );
    bigEndian[5]            = 2; // ELFDATA2MSB
    SW_EXPECT_FALSE( ModuleLibraryPatch::readSoname( bigEndian, soname ) );

    const vector<uint8> withoutSoname = ElfImage::make( "", { "libEngine.so" } );
    SW_EXPECT_FALSE( ModuleLibraryPatch::readSoname( withoutSoname, soname ) );

    const vector<uint8> pe = PeImage::make( { "Engine.dll" }, {} );
    SW_EXPECT_FALSE( ModuleLibraryPatch::readSoname( pe, soname ) );
    SW_EXPECT_TRUE( soname.empty() );
}

/** @brief [ModuleLibraryPatchTest] 어느 길이로 잘린 ELF 든 읽기는 실패하고 바꾸기는 0 이며 바이트가 그대로다 */
SW_TEST_CASE( ModuleLibraryPatchTest, EveryTruncatedElfLengthIsRejected )
{
    const vector<uint8> whole        = ElfImage::make( "libSWGame.so", { "libEngine.so" } );
    uint32              failedLength = 0;
    for ( size_t length = 0; length < whole.size(); ++length )
    {
        vector<uint8>       cut    = cutTo( whole, length );
        const vector<uint8> before = cut;
        string              soname;
        const bool          bRead     = ModuleLibraryPatch::readSoname( cut, soname );
        const uint32        replaced  = ModuleLibraryPatch::replaceDynamicString( cut, ModuleLibraryPatch::kTagNeeded, "libEngine.so", "libEn0003.so" );
        const bool          bRejected = bRead == false && replaced == 0 && cut == before;
        if ( bRejected == false )
            ++failedLength;
    }
    SW_EXPECT_EQUAL( uint32( 0 ), failedLength );
}

/** @brief [ModuleLibraryPatchTest] 세대 이름은 길이가 같고 확장자 앞 네 글자가 36진 세대다 — 접두어 뒤에 원래 이름 한 글자는 남는다 */
SW_TEST_CASE( ModuleLibraryPatchTest, GenerationNameKeepsLengthAndPrefix )
{
    SW_EXPECT_EQUAL( string( "libSW0011.so" ), ModuleLibraryPatch::makeGenerationName( "libSWGame.so", 37 ) ); // 37 = 36 + 1
    SW_EXPECT_EQUAL( string( "Game_Mai0003.dll" ), ModuleLibraryPatch::makeGenerationName( "Game_Mailbox.dll", 3 ) );
    SW_EXPECT_EQUAL( string( "Game_Mai0011.DLL" ), ModuleLibraryPatch::makeGenerationName( "Game_Mailbox.DLL", 37 ) ); // 확장자는 대소문자를 가리지 않는다
    SW_EXPECT_EQUAL( string( "libA000z.so" ), ModuleLibraryPatch::makeGenerationName( "libAbcde.so", 35 ) );
    SW_EXPECT_EQUAL( string( "libGameFrame000a.so.1" ), ModuleLibraryPatch::makeGenerationName( "libGameFramework.so.1", 10 ) ); // 판 번호가 붙은 SONAME
    SW_EXPECT_TRUE( ModuleLibraryPatch::makeGenerationName( "libAbcd.so", 3 ).empty() );                                         // lib 뒤가 다섯 글자보다 짧다
    SW_EXPECT_TRUE( ModuleLibraryPatch::makeGenerationName( "Game.dll", 3 ).empty() );                                           // 네 글자를 바꾸면 원래 이름이 남지 않는다
    SW_EXPECT_TRUE( ModuleLibraryPatch::makeGenerationName( "GameFramework", 3 ).empty() );                                      // 확장자가 없다
}

/** @brief [ModuleLibraryPatchTest] 일반 · 지연 import 표의 DLL 이름을 따로 읽고, 바꾸기는 일반 표에서만 대소문자를 가리지 않고 한다 */
SW_TEST_CASE( ModuleLibraryPatchTest, PeImportNames )
{
    vector<uint8>  bytes = PeImage::make( { "Engine.dll", "GameFramework.dll" }, { "GameFramework.dll", "Delayed.dll" } );
    vector<string> listName;
    SW_REQUIRE_TRUE( ModuleLibraryPatch::readImportDLLNames( bytes, ModuleLibraryPatch::ImportTable::Load, listName ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listName.size() );
    SW_EXPECT_EQUAL( string( "Engine.dll" ), listName[0] );
    SW_EXPECT_EQUAL( string( "GameFramework.dll" ), listName[1] );
    SW_REQUIRE_TRUE( ModuleLibraryPatch::readImportDLLNames( bytes, ModuleLibraryPatch::ImportTable::Delay, listName ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listName.size() );
    SW_EXPECT_EQUAL( string( "Delayed.dll" ), listName[1] );
    SW_EXPECT_TRUE( ModuleLibraryPatch::hasImportFolder( bytes, ModuleLibraryPatch::ImportTable::Load ) );
    SW_EXPECT_TRUE( ModuleLibraryPatch::hasImportFolder( bytes, ModuleLibraryPatch::ImportTable::Delay ) );

    const vector<uint8> original = bytes;
    SW_EXPECT_EQUAL( uint32( 0 ), ModuleLibraryPatch::replaceImportDLLName( bytes, "GameFramework.dll", "GameFrame03.dll" ) ); // 길이가 다르다
    SW_EXPECT_EQUAL( uint32( 0 ), ModuleLibraryPatch::replaceImportDLLName( bytes, "Delayed.dll", "Delay03.dll" ) );           // 지연 표에만 있는 이름
    SW_EXPECT_TRUE( bytes == original );

    SW_EXPECT_EQUAL( uint32( 1 ), ModuleLibraryPatch::replaceImportDLLName( bytes, "GAMEFRAMEWORK.DLL", "GameFrame0003.dll" ) );
    SW_REQUIRE_TRUE( ModuleLibraryPatch::readImportDLLNames( bytes, ModuleLibraryPatch::ImportTable::Load, listName ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listName.size() );
    SW_EXPECT_EQUAL( string( "GameFrame0003.dll" ), listName[1] );
    SW_REQUIRE_TRUE( ModuleLibraryPatch::readImportDLLNames( bytes, ModuleLibraryPatch::ImportTable::Delay, listName ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listName.size() );
    SW_EXPECT_EQUAL( string( "GameFramework.dll" ), listName[0] ); // 지연 표의 같은 이름은 그대로다
}

/** @brief [ModuleLibraryPatchTest] import 표가 없는 PE32+ 는 빈 목록으로 읽히고, PE32+ 가 아니면 읽지 않는다 */
SW_TEST_CASE( ModuleLibraryPatchTest, PeWithoutImportsAndOtherShapes )
{
    vector<string>      listName{ "stale" };
    const vector<uint8> withoutImports = PeImage::make( {}, {} );
    SW_EXPECT_TRUE( ModuleLibraryPatch::readImportDLLNames( withoutImports, ModuleLibraryPatch::ImportTable::Load, listName ) );
    SW_EXPECT_TRUE( listName.empty() );
    SW_EXPECT_FALSE( ModuleLibraryPatch::hasImportFolder( withoutImports, ModuleLibraryPatch::ImportTable::Load ) );
    SW_EXPECT_FALSE( ModuleLibraryPatch::hasImportFolder( withoutImports, ModuleLibraryPatch::ImportTable::Delay ) );

    vector<uint8> pe32 = PeImage::make( { "Engine.dll" }, {} );
    writeAt( pe32, PeImage::kOptionalHeader, static_cast<uint16>( 0x10B ) ); // PE32
    SW_EXPECT_FALSE( ModuleLibraryPatch::readImportDLLNames( pe32, ModuleLibraryPatch::ImportTable::Load, listName ) );
    SW_EXPECT_FALSE( ModuleLibraryPatch::hasImportFolder( pe32, ModuleLibraryPatch::ImportTable::Load ) );
    SW_EXPECT_EQUAL( uint32( 0 ), ModuleLibraryPatch::replaceImportDLLName( pe32, "Engine.dll", "Engi0003.dll" ) );

    const vector<uint8> elf = ElfImage::make( "libSWGame.so", {} );
    SW_EXPECT_FALSE( ModuleLibraryPatch::readImportDLLNames( elf, ModuleLibraryPatch::ImportTable::Load, listName ) );
}

/** @brief [ModuleLibraryPatchTest] 끝 서술자가 없는 import 표는 4096 번째에서 읽기를 그만둔다 — 깨진 표가 끝없이 돌지 않는다 */
SW_TEST_CASE( ModuleLibraryPatchTest, PeImportTableWithoutEndStopsAtTheLimit )
{
    static constexpr size_t kLimit = 4096;
    vector<string>          listName;
    const vector<uint8>     underLimit = PeImage::make( vector<string_view>( kLimit - 1, string_view{ "Engine.dll" } ), {} );
    SW_REQUIRE_TRUE( ModuleLibraryPatch::readImportDLLNames( underLimit, ModuleLibraryPatch::ImportTable::Load, listName ) );
    SW_EXPECT_EQUAL( kLimit - 1, listName.size() );

    // 서술자 4096 개가 모두 이름을 가리키면 끝 서술자(4097 번째)를 보지 않고 실패한다.
    vector<uint8> atLimit = PeImage::make( vector<string_view>( kLimit, string_view{ "Engine.dll" } ), {} );
    SW_EXPECT_FALSE( ModuleLibraryPatch::readImportDLLNames( atLimit, ModuleLibraryPatch::ImportTable::Load, listName ) );
    SW_EXPECT_TRUE( listName.empty() );
    SW_EXPECT_EQUAL( uint32( 0 ), ModuleLibraryPatch::replaceImportDLLName( atLimit, "Engine.dll", "Engi0003.dll" ) );
}

/** @brief [ModuleLibraryPatchTest] 어느 길이로 잘린 PE 든 그 표의 읽기는 실패하고 바꾸기는 0 이며 바이트가 그대로다 */
SW_TEST_CASE( ModuleLibraryPatchTest, EveryTruncatedPeLengthIsRejected )
{
    const vector<uint8> loadOnly     = PeImage::make( { "Engine.dll", "GameFramework.dll" }, {} );
    const vector<uint8> delayOnly    = PeImage::make( {}, { "Delayed.dll", "GameFramework.dll" } );
    uint32              failedLength = 0;
    for ( size_t length = 0; length < loadOnly.size(); ++length )
    {
        vector<uint8>       cut    = cutTo( loadOnly, length );
        const vector<uint8> before = cut;
        vector<string>      listName;
        const bool          bRead     = ModuleLibraryPatch::readImportDLLNames( cut, ModuleLibraryPatch::ImportTable::Load, listName );
        const uint32        replaced  = ModuleLibraryPatch::replaceImportDLLName( cut, "Engine.dll", "Engi0003.dll" );
        const bool          bRejected = bRead == false && replaced == 0 && cut == before;
        if ( bRejected == false )
            ++failedLength;
    }
    for ( size_t length = 0; length < delayOnly.size(); ++length )
    {
        const vector<uint8> cut = cutTo( delayOnly, length );
        vector<string>      listName;
        if ( ModuleLibraryPatch::readImportDLLNames( cut, ModuleLibraryPatch::ImportTable::Delay, listName ) )
            ++failedLength;
    }
    SW_EXPECT_EQUAL( uint32( 0 ), failedLength );
}

/** @brief [ModuleLibraryPatchTest] 다이제스트는 표식 뒤에 소문자 16진 40 글자가 온전히 붙은 첫 자리다 — 글자가 아닌 표식은 건너뛴다 */
SW_TEST_CASE( ModuleLibraryPatchTest, EngineABIDigestSkipsMarkersWithoutDigits )
{
    const string_view marker{ ModuleLibraryPatch::kEngineABIDigestMarker };
    vector<uint8>     bytes;
    appendText( bytes, "head" );
    appendText( bytes, marker );
    appendText( bytes, "this text is not forty hex digits at all" ); // 모듈 안의 표식 상수처럼 뒤가 다이제스트가 아닌 자리
    appendText( bytes, marker );
    appendText( bytes, kDigestDigits );
    appendText( bytes, "tail" );

    string digest;
    SW_REQUIRE_TRUE( ModuleLibraryPatch::tryGetEngineABIDigest( bytes, digest ) );
    SW_EXPECT_EQUAL( marker.size() + ModuleLibraryPatch::kEngineABIDigestDigits, digest.size() );
    SW_EXPECT_TRUE( StringUtil::startsWith( digest, marker ) );
    SW_EXPECT_TRUE( StringUtil::endsWith( digest, kDigestDigits ) );

    vector<uint8> shortDigits;
    appendText( shortDigits, marker );
    appendText( shortDigits, string_view{ kDigestDigits }.substr( 0, ModuleLibraryPatch::kEngineABIDigestDigits - 1 ) );
    SW_EXPECT_FALSE( ModuleLibraryPatch::tryGetEngineABIDigest( shortDigits, digest ) );

    vector<uint8> upperDigits;
    appendText( upperDigits, marker );
    appendText( upperDigits, "0123456789ABCDEF0123456789ABCDEF01234567" );
    SW_EXPECT_FALSE( ModuleLibraryPatch::tryGetEngineABIDigest( upperDigits, digest ) );
    SW_EXPECT_FALSE( ModuleLibraryPatch::tryGetEngineABIDigest( vector<uint8>{}, digest ) );
}

SW_TEST_FILE_END()
