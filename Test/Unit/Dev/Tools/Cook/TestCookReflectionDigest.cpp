#include "pch.h"

#include "Core/Delegate/Delegate.h"
#include "Core/String/StringBuilder.h"
#include "Core/Task/TaskArgs.h"

#include "Dev/Tools/Cook/CookReflectionDigest.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Content/CookJob.h"

#include "Foundation/Reflection/FunctionInfo.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Reflection/ScopedTestModule.h"
#include "Unit/Engine/Data/Reflection/TypeRegistryTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <memory>
#include <new>

SW_TEST_FILE_BEGIN( TestCookReflectionDigest )

// CookReflectionDigestTest — 쿠킹 키의 직렬화 형식 스냅숏: 저작 칸의 배치(역할 · 형식 · 기반), 쿠킹 결과를 정하는 메타데이터, 쿠킹본 형식 판이 바뀌면 다르고 쿠킹본이 싣지 않는 역할(SaveGame)은 같다(nogpu).

using namespace sw;

namespace
{
    /** @struct CookReflectionDigestTestAccess @brief `CookReflectionDigest` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CookReflectionDigestTestAccess
    {
        static constexpr const utf8* kFoldFormats = "foldFormats";

        static uint64 foldFormats( uint64 digest, vector_reference<const FormatDesc> listFormat ) { return test::ReflectedMethod<uint64( uint64, vector_reference<const FormatDesc> )>::callStatic<CookReflectionDigest>( kFoldFormats, digest, listFormat ); }
    };

    struct DigestSample
    {
        int32 _value;
    };

    struct DigestTestUtil
    {
        static PropertyInfo makeProperty( const utf8* pName, const utf8* pTypeName ) { return PropertyInfo{ hashed_string( pName ), hashed_string( pTypeName ), 0 }; }

        static TypeInfo makeType( const utf8* pName, const utf8* pParentName )
        {
            StringBuilder<constant::buffer::kMax128> qualified;
            qualified.appendFormat( "swtest::%#", pName );
            TypeInfo info;
            info._name               = hashed_string( pName );
            info._fullyQualifiedName = hashed_string( qualified.view() );
            info._moduleName         = hashed_string( "TestCookDigest" );
            info._size               = 8;
            if ( pParentName != nullptr )
            {
                StringBuilder<constant::buffer::kMax128> parent;
                parent.appendFormat( "swtest::%#", pParentName );
                info._parentFullyQualifiedName = hashed_string( parent.view() );
            }
            return info;
        }

        /** @brief @p type 을 등록(다시 등록)한 뒤의 지문입니다. */
        static uint64 computeWith( const TypeInfo& type )
        {
            TypeRegistry& registry = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
            TypeRegistryTestAccess::registerClass( registry, type );
            return CookReflectionDigest::compute( registry );
        }
    };
} // namespace

/** @brief [CookReflectionDigestTest] 저장 역할 · 원소 형식 · 에셋 경로 표시가 바뀌면 지문이 다르고, SaveGame 만 바꾸면 같다 */
SW_TEST_CASE( CookReflectionDigestTest, RolesAndMetadataChangeTheDigest )
{
    const test::ScopedTestModule scopedModule( "TestCookDigest" );
    TypeInfo                     type = DigestTestUtil::makeType( "DigestRole", nullptr );
    type._listProperty                = { DigestTestUtil::makeProperty( "_value", "int32" ) };
    const uint64 plain                = DigestTestUtil::computeWith( type );
    SW_EXPECT_EQUAL( plain, DigestTestUtil::computeWith( type ) );

    const auto computeEdited = [&type]( void ( *pEdit )( PropertyMetadata& ) )
    {
        TypeInfo edited = type;
        pEdit( edited._listProperty[0]._metadata.edit() );
        return DigestTestUtil::computeWith( edited );
    };
    SW_EXPECT_EQUAL( plain, computeEdited( []( PropertyMetadata& metadata )
    { metadata._flags |= PropertyMetadataFlag::SaveGame; } ) );
    SW_EXPECT_TRUE( plain != computeEdited( []( PropertyMetadata& metadata )
    { metadata._flags |= PropertyMetadataFlag::NoSave; } ) );
    SW_EXPECT_TRUE( plain != computeEdited( []( PropertyMetadata& metadata )
    { metadata._flags |= PropertyMetadataFlag::RuntimeState; } ) );
    SW_EXPECT_TRUE( plain != computeEdited( []( PropertyMetadata& metadata )
    { metadata._flags |= PropertyMetadataFlag::Required; } ) );
    SW_EXPECT_TRUE( plain != computeEdited( []( PropertyMetadata& metadata )
    { metadata._flags |= PropertyMetadataFlag::AssetPath; } ) );

    type._listProperty[0]._container._elementTypeName = hashed_string( "float32" );
    SW_EXPECT_TRUE( plain != DigestTestUtil::computeWith( type ) );
}

/** @brief [CookReflectionDigestTest] 생성자가 주는 기본값만 다른 타입은 지문이 다르고, 만들 때마다 다른 값은 지문에 들지 않는다 */
SW_TEST_CASE( CookReflectionDigestTest, ConstructorDefaultsChangeTheDigest )
{
    const test::ScopedTestModule scopedModule( "TestCookDigest" );
    TypeInfo                     type = DigestTestUtil::makeType( "DigestDefault", nullptr );
    type._listProperty                = { DigestTestUtil::makeProperty( "_value", "int32" ) };
    type._size                        = sizeof( DigestSample );
    type._destroyInstance             = []( void* pInstance )
    { std::destroy_at( static_cast<DigestSample*>( pInstance ) ); };

    const auto computeConstructed = [&type]( Delegate<TaskValue( void*, const TaskArgs& )> constructor )
    {
        FunctionInfo method;
        method._name            = "$ctor";
        method._hashName        = hashed_string( "$ctor" );
        method._invoker         = std::move( constructor );
        TypeInfo constructed    = type;
        constructed._listMethod = { method };
        return DigestTestUtil::computeWith( constructed );
    };
    const auto makeConstructor = []( const int32 value )
    {
        return SW_DELEGATE_LAMBDA( Delegate<TaskValue( void*, const TaskArgs& )>, [value]( void* pMemory, const TaskArgs& ) -> TaskValue
        {
            new ( pMemory ) DigestSample{ value };
            return TaskValue{};
        } );
    };
    const uint64 withOne = computeConstructed( makeConstructor( 1 ) );
    SW_EXPECT_EQUAL( withOne, computeConstructed( makeConstructor( 1 ) ) );
    SW_EXPECT_TRUE( withOne != computeConstructed( makeConstructor( 2 ) ) );

    // 만들 때마다 다른 값(GUID · 런타임 id)은 기본값이 아니다 — 쿠킹마다 키가 달라지지 않는다.
    int32      nextValue       = 0;
    const auto makeEachTimeNew = [&nextValue]()
    {
        return SW_DELEGATE_LAMBDA( Delegate<TaskValue( void*, const TaskArgs& )>, [&nextValue]( void* pMemory, const TaskArgs& ) -> TaskValue
        {
            new ( pMemory ) DigestSample{ ++nextValue };
            return TaskValue{};
        } );
    };
    const uint64 eachTimeNew = computeConstructed( makeEachTimeNew() );
    SW_EXPECT_EQUAL( eachTimeNew, computeConstructed( makeEachTimeNew() ) );
}

/** @brief [CookReflectionDigestTest] 자기 칸이 같고 기반만 다른 타입은 지문이 다르다 */
SW_TEST_CASE( CookReflectionDigestTest, BaseTypeChangesTheDigest )
{
    const test::ScopedTestModule scopedModule( "TestCookDigest" );
    TypeInfo                     baseA = DigestTestUtil::makeType( "DigestBaseA", nullptr );
    baseA._listProperty                = { DigestTestUtil::makeProperty( "_a", "int32" ) };
    TypeInfo baseB                     = DigestTestUtil::makeType( "DigestBaseB", nullptr );
    baseB._listProperty                = { DigestTestUtil::makeProperty( "_b", "int32" ) };
    (void)DigestTestUtil::computeWith( baseA );
    (void)DigestTestUtil::computeWith( baseB );

    TypeInfo derived      = DigestTestUtil::makeType( "DigestDerived", "DigestBaseA" );
    derived._listProperty = { DigestTestUtil::makeProperty( "_own", "int32" ) };
    const uint64 fromA    = DigestTestUtil::computeWith( derived );
    derived._parentFullyQualifiedName    = baseB._fullyQualifiedName;
    SW_EXPECT_TRUE( fromA != DigestTestUtil::computeWith( derived ) );
}

/**
 * @brief [CookReflectionDigestTest] 쿠킹본 형식의 표나 판이 바뀌면 지문과, 그 지문을 설정 해시로 쓴 작업 키가 바뀐다
 * @details 직렬화 코드는 코드 지문(`CookCodeInputs.json`)에 없다. 형식을 바꾸고 판을 올리면 이 지문이 옛 DDC 항목을 비켜 가야 한다(언리얼 DDC 판 GUID 자리).
 */
SW_TEST_CASE( CookReflectionDigestTest, FormatVersionChangesTheCookKey )
{
    const FormatDesc arrFormat[] = {
        FormatDesc{ "SWSC", 1 },
        FormatDesc{ "SWPF" }
    };
    const FormatDesc arrRaised[] = {
        FormatDesc{ "SWSC", 2 },
        FormatDesc{ "SWPF" }
    };
    const FormatDesc arrOtherTag[] = {
        FormatDesc{ "SWSX", 1 },
        FormatDesc{ "SWPF" }
    };
    const uint64 schemaDigest = 0x1234u;
    const uint64 plain        = CookReflectionDigestTestAccess::foldFormats( schemaDigest, arrFormat );
    const uint64 raised       = CookReflectionDigestTestAccess::foldFormats( schemaDigest, arrRaised );
    SW_EXPECT_EQUAL( plain, CookReflectionDigestTestAccess::foldFormats( schemaDigest, arrFormat ) );
    SW_EXPECT_TRUE( plain != raised );
    SW_EXPECT_TRUE( plain != CookReflectionDigestTestAccess::foldFormats( schemaDigest, arrOtherTag ) );
    SW_EXPECT_TRUE( plain != CookReflectionDigestTestAccess::foldFormats( schemaDigest + 1, arrFormat ) );

    const auto computeSceneKey = []( const uint64 settingsHash )
    { return CookJob::computeKey( CookJobDesc::make( CookerID::Scene, settingsHash ), {} ); };
    SW_EXPECT_TRUE( computeSceneKey( plain ) != computeSceneKey( raised ) );
}

SW_TEST_FILE_END()
