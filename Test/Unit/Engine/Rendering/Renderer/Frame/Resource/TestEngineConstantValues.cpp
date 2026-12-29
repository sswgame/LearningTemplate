/**
 * @file TestEngineConstantValues.cpp
 * @brief 엔진 상수 값 저장소(`EngineConstantValues`)의 이름 표입니다 — 늘리고 지워도 모든 이름이 제 값을 찾는가.
 */
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Engine/Rendering/Renderer/Frame/AttachmentNames.h"
#include "Engine/Rendering/Renderer/Frame/Resource/EngineConstantValues.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestEngineConstantValues )

using namespace sw;

namespace
{
    /** @struct EngineConstantValuesTestAccess @brief `EngineConstantValues` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EngineConstantValuesTestAccess
    {
        static constexpr const utf8* kListEntryField = "_listEntry";
        static constexpr const utf8* kListIndexField = "_listIndex";
        static constexpr const utf8* kVersionField = "_version";
        static constexpr const utf8* kArrBufferVersionField = "_arrBufferVersion";

        static void clear( EngineConstantValues& self )
        {
            test::ReflectedFieldRead::edit<vector<EngineConstantValues::Entry>>( self, kListEntryField ).clear();
            test::ReflectedFieldRead::edit<vector<uint32>>( self, kListIndexField ).clear();
            ++test::ReflectedFieldRead::edit<uint32>( self, kVersionField );
            for ( uint32& bufferVersion : test::ReflectedFieldRead::edit<EnumArray<EngineConstantBuffer, uint32>>( self, kArrBufferVersionField ) )
            {
                ++bufferVersion;
            }
        }
    };

    struct EngineConstantTestUtil
    {
        static hashed_string makeName( uint32 index )
        {
            array<utf8, 32> text{};
            formatstring( text.data(), text.size(), "g_TestConstant%#", index );
            return hashed_string( text.data() );
        }

        /** @brief 이름의 uint 값입니다(없으면 무효). */
        static uint32 read( const EngineConstantValues& values, uint32 index )
        {
            uint32       size{ 0 };
            const uint8* pBytes = values.find( makeName( index ), size );
            if ( pBytes == nullptr || size != sizeof( uint32 ) )
                return constant::invalid_index::kUint32;
            uint32 value{ 0 };
            Memory::copy( &value, pBytes, sizeof( value ) );
            return value;
        }
    };
} // namespace

/**
 * @brief [EngineConstantValuesTest] 표가 자라는 수(300)를 넣어도 모두 찾고, 가운데를 지우면 그 이름만 없고 뒤 이름은 제 값이다
 * @details 변이: 늘릴 때 옛 항목을 다시 넣지 않으면 첫 단언이, 지운 뒤 번호를 당기지 않으면 뒤 이름 단언이 진다.
 */
SW_TEST_CASE( EngineConstantValuesTest, FindsEveryNameAcrossGrowthAndRemoval )
{
    constexpr uint32     kCount = 300;
    EngineConstantValues values;
    for ( uint32 index = 0; index < kCount; ++index )
    {
        values.setUint( EngineConstantTestUtil::makeName( index ), index * 3u );
    }
    bool bAllFound = true;
    for ( uint32 index = 0; index < kCount; ++index )
    {
        bAllFound = bAllFound && EngineConstantTestUtil::read( values, index ) == index * 3u;
    }
    SW_EXPECT_TRUE( bAllFound );

    const uint32 versionBefore = values.getVersion();
    values.setUint( EngineConstantTestUtil::makeName( 7 ), 21u ); // 같은 값
    SW_EXPECT_EQUAL( versionBefore, values.getVersion() );

    values.remove( EngineConstantTestUtil::makeName( 100 ) );
    SW_EXPECT_EQUAL( constant::invalid_index::kUint32, EngineConstantTestUtil::read( values, 100 ) );
    bool bRestFound = true;
    for ( uint32 index = 101; index < kCount; ++index )
    {
        bRestFound = bRestFound && EngineConstantTestUtil::read( values, index ) == index * 3u;
    }
    SW_EXPECT_TRUE( bRestFound );
    EngineConstantValuesTestAccess::clear( values );
    SW_EXPECT_EQUAL( constant::invalid_index::kUint32, EngineConstantTestUtil::read( values, 1 ) );
}

/**
 * @brief [EngineConstantValuesTest] 버퍼 번호는 그 버퍼의 칸이 바뀔 때만 오른다: 사본은 번호를 이어 받고, PassCB 칸 · 표에 없는 이름 · 같은 값은 View · Frame 번호를 올리지 않는다
 * @details 패스 문맥은 시드의 사본이고 ViewCB · FrameCB 를 다시 채울지 이 번호로 가른다(`ShaderParameterBinder::resolveSharedConstantBuffer`).
 *          변이: 버퍼를 가리지 않고 올리면 둘째 묶음이(패스마다 두 버퍼를 다시 채운다), 뷰 칸을 고쳐도 올리지 않으면 셋째 묶음이 진다(고쳐 쓴 패스를 알리지 못한다).
 */
SW_TEST_CASE( EngineConstantValuesTest, BufferVersionMovesOnlyWithItsOwnConstants )
{
    static_assert( EngineConstantInfo::getBuffer( EngineConstant::ViewPosition ) == EngineConstantBuffer::View &&
                       EngineConstantInfo::getBuffer( EngineConstant::KeyLightColor ) == EngineConstantBuffer::Frame &&
                       EngineConstantInfo::getBuffer( EngineConstant::Flags ) == EngineConstantBuffer::Pass,
                   "이 테스트가 고른 칸의 버퍼가 표와 다르다" );
    const EngineConstantNames& names = EngineConstantNames::getBuiltin();
    EngineConstantValues       seed;
    seed.setFloat4( names.get( EngineConstant::ViewPosition ), float4{ 1.0f, 2.0f, 3.0f, 0.0f } );
    seed.setFloat4( names.get( EngineConstant::KeyLightColor ), float4{ 1.0f, 1.0f, 1.0f, 1.0f } );
    const uint32 viewVersion  = seed.getVersion( EngineConstantBuffer::View );
    const uint32 frameVersion = seed.getVersion( EngineConstantBuffer::Frame );

    EngineConstantValues pass = seed; // 패스 문맥은 시드의 사본이다
    SW_EXPECT_EQUAL( viewVersion, pass.getVersion( EngineConstantBuffer::View ) );
    SW_EXPECT_EQUAL( frameVersion, pass.getVersion( EngineConstantBuffer::Frame ) );

    const uint32 passVersion = pass.getVersion( EngineConstantBuffer::Pass );
    pass.setUint( names.get( EngineConstant::Flags ), 3u );                                   // PassCB 칸
    pass.setUint( EngineConstantTestUtil::makeName( 1 ), 7u );                               // 표에 없는 이름(패스 값)
    pass.setFloat4( names.get( EngineConstant::ViewPosition ), float4{ 1.0f, 2.0f, 3.0f, 0.0f } ); // 같은 값
    SW_EXPECT_EQUAL( viewVersion, pass.getVersion( EngineConstantBuffer::View ) );
    SW_EXPECT_EQUAL( frameVersion, pass.getVersion( EngineConstantBuffer::Frame ) );
    SW_EXPECT_TRUE( pass.getVersion( EngineConstantBuffer::Pass ) != passVersion );

    pass.setFloat4( names.get( EngineConstant::ViewPosition ), float4{ 9.0f, 2.0f, 3.0f, 0.0f } ); // 뷰 칸을 고쳐 썼다
    SW_EXPECT_TRUE( pass.getVersion( EngineConstantBuffer::View ) != viewVersion );
    SW_EXPECT_EQUAL( frameVersion, pass.getVersion( EngineConstantBuffer::Frame ) );
    pass.remove( names.get( EngineConstant::KeyLightColor ) );
    SW_EXPECT_TRUE( pass.getVersion( EngineConstantBuffer::Frame ) != frameVersion );
    SW_EXPECT_EQUAL( viewVersion, seed.getVersion( EngineConstantBuffer::View ) ); // 시드는 그대로다
}

SW_TEST_FILE_END()
