#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Radians.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/SerializeReadParams.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/PropertyRoleUtil.h"
#include "Foundation/Reflection/ReflectValueOps.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Foundation/Reflection/TypedAddress.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Reflection/ReflectionTestSamples.h"
#include "Unit/Engine/Data/Reflection/TypeInfoTestAccess.h"
#include "Unit/Engine/Data/Reflection/TypeRegistryTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestReflectionPropertyRoles )
using namespace sw;

namespace
{
    /** @struct PropertyRoleUtilTestAccess @brief `PropertyRoleUtil` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PropertyRoleUtilTestAccess
    {
        static constexpr const utf8* kBlendProperties = "blendProperties";

        static void blendProperties( const TypeInfo& type, ObjectAddress from, ObjectAddress to, float32 alpha, MutableObjectAddress out, const TypeRegistry& registry ) { test::ReflectedMethod<void( const TypeInfo&, ObjectAddress, ObjectAddress, float32, MutableObjectAddress, const TypeRegistry& )>::callStatic<PropertyRoleUtil>( kBlendProperties, type, from, to, alpha, out, registry ); }
    };

    /** @struct ReflectBuiltinTraitTableTestAccess @brief `ReflectBuiltinTraitTable` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ReflectBuiltinTraitTableTestAccess
    {
        static constexpr const utf8* kHasStateHandHandler = "hasStateHandHandler";

        static constexpr bool hasStateHandHandler( const ReflectBuiltinIndex builtinIndex ) { return test::ReflectedMethod<bool( ReflectBuiltinIndex )>::callStatic<ReflectBuiltinTraitTable>( kHasStateHandHandler, builtinIndex ); }
    };
} // namespace

// ReflectionPropertyRoleTest — 역할 플래그. 네트워크(Replicated · RepNotify) · 세이브(SaveGame) · 시퀀서(Interp)가 읽는 프로퍼티 메타.

namespace
{
    const sw::PropertyInfo* findRoleProperty( const sw::hashed_string& name )
    {
        const sw::TypeInfo* pType = sw::PropertyRoleSubject::StaticType();
        return pType != nullptr ? pType->findProperty( name ) : nullptr;
    }

    sw::SerializeContext makeSaveContext()
    {
        return sw::SerializeContext::deriveFromDefault( sw::SerializePurpose::SaveGame );
    }

    // 래퍼 형식이 정하는 모양 — 표(`ReflectBuiltins.xxx` CONTAINER 줄)의 종류 · State · Fixed 와 생성 코드가 이 값으로 대조한다.
    using VectorWrapperT = sw::VectorWrapper<sw::vector<int32>>;
    using SetWrapperT    = sw::SetWrapper<sw::set<int32>>;
    using ArrayWrapperT  = sw::ArrayWrapper<int32[4]>;
    using MapWrapperT    = sw::MapWrapper<sw::map<int32, int32>>;
    static_assert( sw::ContainerWrapperOf<VectorWrapperT>::getChecked<sw::ContainerCategory::Sequence, true, false>() != nullptr );
    static_assert( sw::ContainerWrapperOf<SetWrapperT>::getChecked<sw::ContainerCategory::Sequence, false, false>() != nullptr );
    static_assert( sw::ContainerWrapperOf<ArrayWrapperT>::getChecked<sw::ContainerCategory::Sequence, true, true>() != nullptr );
    static_assert( sw::ContainerWrapperOf<MapWrapperT>::getChecked<sw::ContainerCategory::Map, false, false>() != nullptr );
    static_assert( sw::ContainerWrapperOf<SetWrapperT>::kStateCarried == false, "집합에 State 를 달면 `getChecked` 가 컴파일을 멈춰야 한다" );
    static_assert( sw::ContainerWrapperOf<VectorWrapperT>::kCategory != sw::ContainerCategory::Map, "시퀀스 래퍼를 Map 이라 적으면 `getChecked` 가 컴파일을 멈춰야 한다" );
} // namespace

/**
 * @brief [ReflectionPropertyRoleTest] 역할 애노테이션이 프로퍼티 메타에 닿는다 — RepNotify 는 Replicated 를 켠다
 */
SW_TEST_CASE( ReflectionPropertyRoleTest, AnnotationsReachPropertyMetadata )
{
    const sw::TypeInfo*     pType         = sw::PropertyRoleSubject::StaticType();
    const sw::PropertyInfo* pHealth       = findRoleProperty( "_health" );
    const sw::PropertyInfo* pGold         = findRoleProperty( "_gold" );
    const sw::PropertyInfo* pSessionScore = findRoleProperty( "_sessionScore" );
    const sw::PropertyInfo* pOpacity      = findRoleProperty( "_opacity" );
    SW_REQUIRE_NOT_NULL( pType );
    SW_REQUIRE_NOT_NULL( pHealth );
    SW_REQUIRE_NOT_NULL( pGold );
    SW_REQUIRE_NOT_NULL( pSessionScore );
    SW_REQUIRE_NOT_NULL( pOpacity );

    SW_EXPECT_TRUE( pHealth->_metadata->hasFlag( sw::PropertyMetadataFlag::Replicated ) );
    SW_EXPECT_TRUE( pHealth->_metadata->_repNotify == sw::hashed_string( "onHealthReplicated" ) );
    SW_EXPECT_NOT_NULL( pHealth->_pRepNotify );

    SW_EXPECT_TRUE( pGold->_metadata->hasFlag( sw::PropertyMetadataFlag::SaveGame ) );
    SW_EXPECT_TRUE( pSessionScore->_metadata->hasFlag( sw::PropertyMetadataFlag::SaveGame ) == false );
    SW_EXPECT_TRUE( pOpacity->_metadata->hasFlag( sw::PropertyMetadataFlag::Interp ) );

    sw::vector<const sw::PropertyInfo*> listReplicated;
    sw::PropertyRoleUtil::collectReplicatedProperties( *pType, listReplicated );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), listReplicated.size() );
    SW_EXPECT_TRUE( listReplicated[0]->_name == sw::hashed_string( "_health" ) );
    SW_EXPECT_TRUE( listReplicated[1]->_name == sw::hashed_string( "_team" ) );
}

/**
 * @brief [ReflectionPropertyRoleTest] RepNotify 는 선언한 모양대로 불린다 — 이전 값을 받는 함수에는 이전 값이, 안 받는 함수에는 아무것도
 */
SW_TEST_CASE( ReflectionPropertyRoleTest, RepNotifyCallsTheDeclaredFunction )
{
    const sw::PropertyInfo* pHealth = findRoleProperty( "_health" );
    const sw::PropertyInfo* pTeam   = findRoleProperty( "_team" );
    const sw::PropertyInfo* pGold   = findRoleProperty( "_gold" );
    SW_REQUIRE_NOT_NULL( pHealth );
    SW_REQUIRE_NOT_NULL( pTeam );
    SW_REQUIRE_NOT_NULL( pGold );

    sw::PropertyRoleSubject subject;
    const int32             oldHealth = subject._health;
    subject._health                   = 40; // 네트워크 계층이 받은 값을 쓴 뒤
    SW_EXPECT_TRUE( sw::PropertyRoleUtil::callRepNotify( *pHealth, sw::MutableObjectAddress{ &subject }, sw::ValueAddress{ &oldHealth } ) );
    SW_EXPECT_EQUAL( 100, subject._oldHealthSeen );

    SW_EXPECT_TRUE( sw::PropertyRoleUtil::callRepNotify( *pTeam, sw::MutableObjectAddress{ &subject }, sw::ValueAddress{ nullptr } ) );
    SW_EXPECT_EQUAL( 1, subject._teamNotifyCount );

    // RepNotify 가 없는 프로퍼티는 부르지 않는다
    SW_EXPECT_FALSE( sw::PropertyRoleUtil::callRepNotify( *pGold, sw::MutableObjectAddress{ &subject }, sw::ValueAddress{ nullptr } ) );
}

/**
 * @brief [ReflectionPropertyRoleTest] SaveGame 이 있는 타입은 세이브 직렬화에서 그것만 쓰고 읽는다 — 나머지는 지금 값 그대로(기본값으로도 되돌리지 않는다)
 */
SW_TEST_CASE( ReflectionPropertyRoleTest, SaveGameOptInWritesOnlyFlaggedProperties )
{
    const sw::TypeInfo* pType = sw::PropertyRoleSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    SW_EXPECT_TRUE( pType->hasSaveGameProperty() );

    sw::PropertyRoleSubject saved;
    saved._gold         = 50;
    saved._heroName     = "Aria";
    saved._health       = 10;
    saved._sessionScore = 99;

    sw::Archive writer;
    SW_REQUIRE_TRUE( sw::BinarySerializer::serialize( &saved, *pType, writer, sw::SerializeWriteParams{}, makeSaveContext() ) );

    sw::PropertyRoleSubject loaded;
    loaded._sessionScore = 5;
    sw::Archive reader( writer.getData(), writer.getSize() );
    SW_REQUIRE_TRUE( sw::BinarySerializer::deserialize( &loaded, *pType, reader, sw::SerializeReadParams{}, makeSaveContext() ).isRead() );
    SW_EXPECT_EQUAL( 50, loaded._gold );
    SW_EXPECT_EQUAL( sw::string( "Aria" ), loaded._heroName );
    SW_EXPECT_EQUAL( 100, loaded._health );     // 쓰지 않았다
    SW_EXPECT_EQUAL( 5, loaded._sessionScore ); // 덮지도, 헤더 초기값 7 로 되돌리지도 않는다

    // 스냅샷 문맥은 전부 쓴다
    const sw::SerializeContext& snapshotContext = sw::SerializeContext::getDefault( sw::SerializePurpose::Snapshot );
    sw::Archive                 fullWriter;
    SW_REQUIRE_TRUE( sw::BinarySerializer::serialize( &saved, *pType, fullWriter, sw::SerializeWriteParams{}, snapshotContext ) );
    sw::PropertyRoleSubject fullLoaded;
    sw::Archive             fullReader( fullWriter.getData(), fullWriter.getSize() );
    SW_REQUIRE_TRUE( sw::BinarySerializer::deserialize( &fullLoaded, *pType, fullReader, sw::SerializeReadParams{}, snapshotContext ).isRead() );
    SW_EXPECT_EQUAL( 10, fullLoaded._health );
    SW_EXPECT_EQUAL( 99, fullLoaded._sessionScore );
    SW_EXPECT_TRUE( fullWriter.getSize() > writer.getSize() );
}

/**
 * @brief [ReflectionPropertyRoleTest] 판정 비트(세이브 · POD · 검증)는 등록이 미리 구한다 — 레지스트리 밖 사본은 구하기 전에는 내려가 있고, 명시 계산이 같은 답을 낸다
 */
SW_TEST_CASE( ReflectionPropertyRoleTest, DerivedFlagsAreBuiltByRegistrationNotByFirstQuery )
{
    const sw::TypeInfo* pType = sw::PropertyRoleSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    SW_EXPECT_TRUE( pType->hasDerivedFlags() );

    sw::TypeInfo copy = *pType; // 사본은 파생 캐시를 비운다(대입 연산자)
    SW_EXPECT_FALSE( copy.hasDerivedFlags() );
    copy.rebuildDerivedCaches();
    copy.computeDerivedFlags( sw::TypeRegistryTestAccess::makeResolver( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
    SW_EXPECT_EQUAL( pType->hasSaveGameProperty(), copy.hasSaveGameProperty() );
    SW_EXPECT_EQUAL( sw::TypeInfoTestAccess::usesPODCopyFastPath( *pType ), sw::TypeInfoTestAccess::usesPODCopyFastPath( copy ) );
    SW_EXPECT_EQUAL( pType->hasValidator(), copy.hasValidator() );
}

/**
 * @brief [ReflectionPropertyRoleTest] 대입은 지어 둔 파생 캐시(이름 맵 · 판정 · 상속 판)를 한 번에 비운다(`TypeInfo::DerivedCache`, `_derived = {}`). 다시 지으면 같은 답이다
 */
SW_TEST_CASE( ReflectionPropertyRoleTest, AssignmentClearsEveryDerivedCache )
{
    const sw::TypeInfo* pType = sw::PropertyRoleSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );

    sw::TypeInfo copy = *pType;
    copy.rebuildDerivedCaches();
    copy.computeDerivedFlags( sw::TypeRegistryTestAccess::makeResolver( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
    SW_REQUIRE_TRUE( sw::TypeInfoTestAccess::isLookupCacheBuilt( copy ) );
    SW_REQUIRE_TRUE( copy.hasDerivedFlags() );

    copy = *pType; // 지어 둔 사본에 다시 대입한다
    SW_EXPECT_FALSE( sw::TypeInfoTestAccess::isLookupCacheBuilt( copy ) );
    SW_EXPECT_FALSE( copy.hasDerivedFlags() );

    copy.rebuildDerivedCaches();
    copy.computeDerivedFlags( sw::TypeRegistryTestAccess::makeResolver( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
    SW_EXPECT_TRUE( sw::TypeInfoTestAccess::isLookupCacheBuilt( copy ) );
    SW_EXPECT_EQUAL( pType->getProperties().size(), copy.getProperties().size() );
    SW_EXPECT_EQUAL( pType->hasSaveGameProperty(), copy.hasSaveGameProperty() );
}

/**
 * @brief [ReflectionPropertyRoleTest] SaveGame 이 하나도 없는 타입은 세이브 문맥에서도 전부 쓴다(옵트인이 아닌 타입은 지금 동작 그대로)
 */
SW_TEST_CASE( ReflectionPropertyRoleTest, TypeWithoutSaveGameSavesEverything )
{
    const sw::TypeInfo* pType = sw::SampleTestSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    SW_EXPECT_FALSE( pType->hasSaveGameProperty() );

    sw::SampleTestSubject saved;
    saved._hp   = 7;
    saved._name = "Saved";
    sw::Archive writer;
    SW_REQUIRE_TRUE( sw::BinarySerializer::serialize( &saved, *pType, writer, sw::SerializeWriteParams{}, makeSaveContext() ) );
    sw::SampleTestSubject loaded;
    sw::Archive           reader( writer.getData(), writer.getSize() );
    SW_REQUIRE_TRUE( sw::BinarySerializer::deserialize( &loaded, *pType, reader, sw::SerializeReadParams{}, makeSaveContext() ).isRead() );
    SW_EXPECT_EQUAL( 7, loaded._hp );
    SW_EXPECT_EQUAL( sw::string( "Saved" ), loaded._name );
}

/**
 * @brief [ReflectionPropertyRoleTest] 값 트랙이 Interp 프로퍼티를 섞는다 — 실수 선형 · 정수 반올림 · 벡터 · 회전(slerp), 섞을 수 없는 타입은 거절
 */
SW_TEST_CASE( ReflectionPropertyRoleTest, InterpBlendsNumbersVectorsAndRotations )
{
    const sw::TypeInfo*     pType     = sw::PropertyRoleSubject::StaticType();
    const sw::PropertyInfo* pOpacity  = findRoleProperty( "_opacity" );
    const sw::PropertyInfo* pStep     = findRoleProperty( "_step" );
    const sw::PropertyInfo* pOffset   = findRoleProperty( "_offset" );
    const sw::PropertyInfo* pRotation = findRoleProperty( "_rotation" );
    SW_REQUIRE_NOT_NULL( pType );
    SW_REQUIRE_NOT_NULL( pOpacity );
    SW_REQUIRE_NOT_NULL( pStep );
    SW_REQUIRE_NOT_NULL( pOffset );
    SW_REQUIRE_NOT_NULL( pRotation );

    sw::PropertyRoleSubject subject;
    const float32           opacityFrom = 0.0f;
    const float32           opacityTo   = 1.0f;
    SW_REQUIRE_TRUE( sw::PropertyRoleUtil::applyInterpolated( *pOpacity, sw::MutableObjectAddress{ &subject }, sw::ValueAddress{ &opacityFrom }, sw::ValueAddress{ &opacityTo }, 0.25f, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
    SW_EXPECT_NEAR( 0.25f, subject._opacity, 1e-5f );

    const int32 stepFrom = 0;
    const int32 stepTo   = 10;
    SW_REQUIRE_TRUE( sw::PropertyRoleUtil::applyInterpolated( *pStep, sw::MutableObjectAddress{ &subject }, sw::ValueAddress{ &stepFrom }, sw::ValueAddress{ &stepTo }, 0.46f, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
    SW_EXPECT_EQUAL( 5, subject._step );

    const sw::float3 offsetFrom( 0.0f, 0.0f, 0.0f );
    const sw::float3 offsetTo( 2.0f, 4.0f, -8.0f );
    SW_REQUIRE_TRUE( sw::PropertyRoleUtil::applyInterpolated( *pOffset, sw::MutableObjectAddress{ &subject }, sw::ValueAddress{ &offsetFrom }, sw::ValueAddress{ &offsetTo }, 0.5f, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
    SW_EXPECT_NEAR( 1.0f, subject._offset._x, 1e-5f );
    SW_EXPECT_NEAR( -4.0f, subject._offset._z, 1e-5f );

    const sw::quaternion rotationFrom = sw::quaternion::Identity;
    const sw::quaternion rotationTo   = sw::quaternion::makeFromYawPitchRoll( sw::float3( 1.0f, 0.0f, 0.0f ) );
    SW_REQUIRE_TRUE( sw::PropertyRoleUtil::applyInterpolated( *pRotation, sw::MutableObjectAddress{ &subject }, sw::ValueAddress{ &rotationFrom }, sw::ValueAddress{ &rotationTo }, 1.0f, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
    SW_EXPECT_NEAR( rotationTo._w, subject._rotation._w, 1e-4f );

    // 글은 섞지 않는다
    const sw::TypeInfo* pSample = sw::SampleTestSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pSample );
    const sw::PropertyInfo* pName = pSample->findProperty( "_name" );
    SW_REQUIRE_NOT_NULL( pName );
    sw::SampleTestSubject textSubject;
    const sw::string      textFrom( "a" );
    const sw::string      textTo( "b" );
    SW_EXPECT_FALSE( sw::PropertyRoleUtil::applyInterpolated( *pName, sw::MutableObjectAddress{ &textSubject }, sw::ValueAddress{ &textFrom }, sw::ValueAddress{ &textTo }, 0.5f, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );

    size_t interpCount = 0;
    for ( const sw::PropertyInfo& prop : pType->getProperties() )
    {
        if ( prop._metadata->hasFlag( sw::PropertyMetadataFlag::Interp ) )
            ++interpCount;
    }
    SW_EXPECT_EQUAL( static_cast<size_t>( 4 ), interpCount );
}

/**
 * @brief [ReflectionPropertyRoleTest] 각(`Radians`) 칸도 섞는다 — 라디안 값을 감지 않고 직선으로 잇는다(float32 각 칸이던 때와 같은 값)
 */
SW_TEST_CASE( ReflectionPropertyRoleTest, InterpBlendsRadians )
{
    const sw::PropertyInfo angleProp( sw::hashed_string( "_angle" ), sw::hashed_string( "Radians" ), 0 ); // 오프셋 0 — 인스턴스 주소가 곧 값 주소다
    const sw::Radians      from = sw::Radians::fromDegrees( 40.0f );
    const sw::Radians      to   = sw::Radians::fromDegrees( 80.0f );
    sw::Radians            out{};
    SW_REQUIRE_TRUE( sw::PropertyRoleUtil::applyInterpolated( angleProp, sw::MutableObjectAddress{ &out }, sw::ValueAddress{ &from }, sw::ValueAddress{ &to }, 0.5f, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
    SW_EXPECT_NEAR( sw::Radians::fromDegrees( 60.0f ).radians(), out.radians(), 1e-6f );
}

/**
 * @brief [ReflectionPropertyRoleTest] 2^53 을 넘는 64 비트 정수도 끝점에서는 그 값 그대로이고 사이 값은 두 끝 사이의 정수다(감사 AC)
 * @details 값을 float64 로 바꿔 섞던 때는 alpha 0 에서도 2^53 + 1 이 2^53 이 됐고, uint64 끝 가까이는 실수 → 정수 변환이 범위를 넘었다(정의되지 않음).
 */
SW_TEST_CASE( ReflectionPropertyRoleTest, InterpKeepsWideIntegersExact )
{
    const sw::PropertyInfo signedProp( sw::hashed_string( "_wide" ), sw::hashed_string( "int64" ), 0 ); // 오프셋 0 — 인스턴스 주소가 곧 값 주소다
    constexpr int64        kWide       = ( int64{ 1 } << 53 ) + 1;
    const int64            wideFrom    = kWide;
    const int64            wideTo      = kWide + 1000;
    int64                  wideOut     = 0;
    const auto             blendSigned = [&signedProp, &wideOut]( const int64& from, const int64& to, float32 alpha )
    {
        wideOut = 0;
        return sw::PropertyRoleUtil::applyInterpolated( signedProp, sw::MutableObjectAddress{ &wideOut }, sw::ValueAddress{ &from }, sw::ValueAddress{ &to }, alpha, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() );
    };
    SW_REQUIRE_TRUE( blendSigned( wideFrom, wideTo, 0.0f ) );
    SW_EXPECT_EQUAL( wideFrom, wideOut );
    SW_REQUIRE_TRUE( blendSigned( wideFrom, wideTo, 1.0f ) );
    SW_EXPECT_EQUAL( wideTo, wideOut );
    SW_REQUIRE_TRUE( blendSigned( wideFrom, wideTo, 0.5f ) );
    SW_EXPECT_EQUAL( wideFrom + 500, wideOut );
    SW_REQUIRE_TRUE( blendSigned( wideTo, wideFrom, 0.25f ) ); // 내려가는 방향
    SW_EXPECT_EQUAL( wideTo - 250, wideOut );

    // 형식의 두 끝 사이도 넘치지 않는다
    constexpr int64 kMin = std::numeric_limits<int64>::min();
    constexpr int64 kMax = std::numeric_limits<int64>::max();
    SW_REQUIRE_TRUE( blendSigned( kMin, kMax, 0.0f ) );
    SW_EXPECT_EQUAL( kMin, wideOut );
    SW_REQUIRE_TRUE( blendSigned( kMin, kMax, 1.0f ) );
    SW_EXPECT_EQUAL( kMax, wideOut );
    SW_REQUIRE_TRUE( blendSigned( kMin, kMax, 0.5f ) );
    SW_EXPECT_EQUAL( int64{ 0 }, wideOut );

    const sw::PropertyInfo unsignedProp( sw::hashed_string( "_wideUnsigned" ), sw::hashed_string( "uint64" ), 0 );
    constexpr uint64       kUnsignedMax = ~uint64{ 0 };
    const uint64           nearMax      = kUnsignedMax - 10;
    uint64                 unsignedOut  = 0;
    SW_REQUIRE_TRUE( sw::PropertyRoleUtil::applyInterpolated( unsignedProp, sw::MutableObjectAddress{ &unsignedOut }, sw::ValueAddress{ &nearMax }, sw::ValueAddress{ &kUnsignedMax }, 1.0f, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
    SW_EXPECT_EQUAL( kUnsignedMax, unsignedOut );
    SW_REQUIRE_TRUE( sw::PropertyRoleUtil::applyInterpolated( unsignedProp, sw::MutableObjectAddress{ &unsignedOut }, sw::ValueAddress{ &nearMax }, sw::ValueAddress{ &kUnsignedMax }, 0.5f, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
    SW_EXPECT_EQUAL( kUnsignedMax - 5, unsignedOut );
    SW_REQUIRE_TRUE( sw::PropertyRoleUtil::applyInterpolated( unsignedProp, sw::MutableObjectAddress{ &unsignedOut }, sw::ValueAddress{ &nearMax }, sw::ValueAddress{ &kUnsignedMax }, 0.0f, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
    SW_EXPECT_EQUAL( nearMax, unsignedOut );
}

/**
 * @brief [ReflectionPropertyRoleTest] `blendProperties` 는 섞을 수 있는 칸을 모두 섞고 섞을 수 없는 칸(글)은 건드리지 않는다. `blendValues` 는 그 칸을 절반에서 바꾼다
 */
SW_TEST_CASE( ReflectionPropertyRoleTest, BlendPropertiesMixesBlendableValuesAndLeavesTheRest )
{
    const sw::TypeInfo* pType = sw::PropertyRoleSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pType );

    sw::PropertyRoleSubject from;
    from._opacity  = 0.0f;
    from._step     = 0;
    from._health   = 10;
    from._heroName = "from";
    from._offset   = sw::float3( 0.0f, 0.0f, 0.0f );
    sw::PropertyRoleSubject to;
    to._opacity  = 1.0f;
    to._step     = 10;
    to._health   = 30;
    to._heroName = "to";
    to._offset   = sw::float3( 2.0f, 4.0f, -8.0f );

    sw::PropertyRoleSubject out;
    out._heroName = "untouched";
    PropertyRoleUtilTestAccess::blendProperties( *pType, sw::ObjectAddress{ &from }, sw::ObjectAddress{ &to }, 0.5f, sw::MutableObjectAddress{ &out }, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() );
    SW_EXPECT_NEAR( 0.5f, out._opacity, 1e-6f );
    SW_EXPECT_EQUAL( 5, out._step );
    SW_EXPECT_EQUAL( 20, out._health ); // `Interp` 를 적지 않았어도 섞을 수 있는 형식의 칸은 섞는다
    SW_EXPECT_NEAR( 1.0f, out._offset._x, 1e-6f );
    SW_EXPECT_NEAR( -4.0f, out._offset._z, 1e-6f );
    SW_EXPECT_EQUAL( sw::string( "untouched" ), out._heroName );

    const sw::PropertyRoleSubject early = sw::PropertyRoleUtil::blendValues( from, to, 0.25f, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() );
    const sw::PropertyRoleSubject late  = sw::PropertyRoleUtil::blendValues( from, to, 0.75f, sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() );
    SW_EXPECT_EQUAL( sw::string( "from" ), early._heroName );
    SW_EXPECT_EQUAL( sw::string( "to" ), late._heroName );
    SW_EXPECT_NEAR( 0.25f, early._opacity, 1e-6f );
    SW_EXPECT_NEAR( 0.75f, late._opacity, 1e-6f );
}

/**
 * @brief [ReflectionPropertyRoleTest] 등록된 모든 타입에서 RepNotify 는 부를 함수가 있다(파서 검사가 빠지면 여기서 걸린다)
 */
SW_TEST_CASE( ReflectionPropertyRoleTest, EveryRegisteredRolePropertyIsUsable )
{
    sw::string failures;
    sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().forEachType( [&failures]( const sw::TypeInfo& type )
    {
        for ( const sw::PropertyInfo& prop : type._listProperty )
        {
            if ( prop._metadata->_repNotify.empty() == false && prop._pRepNotify == nullptr )
            {
                sw::StringBuilder<sw::constant::buffer::kMax256> failure;
                failure.appendFormat( "%#::%# (RepNotify) ", type._fullyQualifiedName.c_str(), prop._name.c_str() );
                failures += failure.view();
            }
        }
    } );
    SW_EXPECT_TRUE_MSG( failures.empty(), failures.c_str() );
}

/**
 * @brief [ReflectionPropertyRoleTest] 내장 표의 Layout 이 성분 수와 크기를 정한다 — f32 · i32 는 멤버 수 × 4 바이트가 등록된 크기이고, num · angle 은 성분 하나, none · ticks 는 0 이다
 * @details 모양마다의 성분 수는 목록(`SW_REFLECT_BUILTIN_LAYOUT_LIST`)의 칸이다. 여기서는 크기 규칙이 있는 모양(f32 · i32 · ticks)과 모양마다 한 줄씩의 수를 본다.
 */
SW_TEST_CASE( ReflectionPropertyRoleTest, BuiltinLayoutGivesComponentCountAndSize )
{
    const sw::TypeRegistry& registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    for ( size_t index = 0; index < static_cast<size_t>( sw::ReflectBuiltinIndex::kCount ); ++index )
    {
        const sw::ReflectBuiltinIndex  builtinIndex = static_cast<sw::ReflectBuiltinIndex>( index );
        const sw::ReflectBuiltinTraits traits       = sw::ReflectBuiltinTraitTable::get( builtinIndex );
        const sw::hashed_string&       typeName     = sw::ReflectBuiltinInfo::getBuiltinTypeName( builtinIndex );
        const uint8                    count        = sw::ReflectBuiltinInfo::getBuiltinComponentCount( builtinIndex );
        switch ( traits._layout )
        {
            case sw::ReflectBuiltinLayout::Float32:
            case sw::ReflectBuiltinLayout::Int32:
            {
                const sw::TypeInfo* pType = registry.findType( typeName );
                SW_REQUIRE_TRUE_MSG( pType != nullptr, typeName.c_str() );
                SW_EXPECT_TRUE_MSG( count > 0 && pType->_size == static_cast<size_t>( count ) * sizeof( float32 ), typeName.c_str() );
                break;
            }
            case sw::ReflectBuiltinLayout::Ticks: // 성분으로 섞지 않는 int64 틱 하나다
            {
                const sw::TypeInfo* pType = registry.findType( typeName );
                SW_REQUIRE_TRUE_MSG( pType != nullptr, typeName.c_str() );
                SW_EXPECT_TRUE_MSG( count == 0 && pType->_size == sizeof( int64 ), typeName.c_str() );
                break;
            }
            default: // 크기 규칙이 없는 모양(none · num · angle)
            {
                SW_EXPECT_TRUE_MSG( count <= 1, typeName.c_str() );
                break;
            }
        }
    }
    SW_EXPECT_EQUAL( static_cast<uint8>( 1 ), sw::ReflectBuiltinInfo::getBuiltinComponentCount( sw::ReflectBuiltinIndex::kfloat32 ) );
    SW_EXPECT_EQUAL( static_cast<uint8>( 1 ), sw::ReflectBuiltinInfo::getBuiltinComponentCount( sw::ReflectBuiltinIndex::kRadians ) );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0 ), sw::ReflectBuiltinInfo::getBuiltinComponentCount( sw::ReflectBuiltinIndex::kbool ) );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0 ), sw::ReflectBuiltinInfo::getBuiltinComponentCount( sw::ReflectBuiltinIndex::khalf2 ) );
    SW_EXPECT_EQUAL( static_cast<uint8>( 3 ), sw::ReflectBuiltinInfo::getBuiltinComponentCount( sw::ReflectBuiltinIndex::kEulerAngles ) );
    SW_EXPECT_EQUAL( static_cast<uint8>( 2 ), sw::ReflectBuiltinInfo::getBuiltinComponentCount( sw::ReflectBuiltinIndex::kint2 ) );
    SW_EXPECT_TRUE( sw::ReflectBuiltinTraitTable::get( sw::ReflectBuiltinIndex::kint2 )._layout == sw::ReflectBuiltinLayout::Int32 );
    SW_EXPECT_EQUAL( static_cast<uint8>( 16 ), sw::ReflectBuiltinInfo::getBuiltinComponentCount( sw::ReflectBuiltinIndex::kfloat4x4 ) );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0 ), sw::ReflectBuiltinInfo::getBuiltinComponentCount( sw::ReflectBuiltinIndex::kNone ) );
}

/**
 * @brief [ReflectionPropertyRoleTest] 상태 직렬화 · 해시가 싣는 시퀀스는 차례가 정해진 평평한 시퀀스뿐이다 — 집합 · 맵은 nullptr(`PropertyInfo::findStateSequence`)
 * @details 래퍼 가상 함수(`allowsInPlaceElementWrite` · `isFixedSize`)가 같은 형식의 정적 값과 같아 표 · 생성 코드 · 런타임 판정이 한 값을 본다.
 */
SW_TEST_CASE( ReflectionPropertyRoleTest, StateSequenceIsTheOrderedFlatSequence )
{
    const auto makeContainer = []( const sw::ContainerCategory category, const sw::IContainerWrapper* pWrapper )
    { return sw::PropertyInfo( sw::hashed_string( "_list" ), sw::hashed_string( "container" ), 0, true, category, sw::hashed_string( "int32" ), {}, pWrapper ); };
    const sw::PropertyInfo vectorProp = makeContainer( sw::ContainerCategory::Sequence, &sw::ContainerWrapperOf<VectorWrapperT>::kInstance );
    const sw::PropertyInfo arrayProp  = makeContainer( sw::ContainerCategory::Sequence, &sw::ContainerWrapperOf<ArrayWrapperT>::kInstance );
    const sw::PropertyInfo setProp    = makeContainer( sw::ContainerCategory::Sequence, &sw::ContainerWrapperOf<SetWrapperT>::kInstance );
    const sw::PropertyInfo mapProp    = makeContainer( sw::ContainerCategory::Map, &sw::ContainerWrapperOf<MapWrapperT>::kInstance );
    const sw::PropertyInfo scalarProp( sw::hashed_string( "_value" ), sw::hashed_string( "int32" ), 0 );

    SW_EXPECT_TRUE( vectorProp.findStateSequence() != nullptr );
    SW_EXPECT_TRUE( arrayProp.findStateSequence() != nullptr );
    SW_EXPECT_TRUE( setProp.findStateSequence() == nullptr );
    SW_EXPECT_TRUE( mapProp.findStateSequence() == nullptr );
    SW_EXPECT_TRUE( scalarProp.findStateSequence() == nullptr );
    SW_EXPECT_TRUE( sw::ContainerWrapperOf<ArrayWrapperT>::kInstance.isFixedSize() );
    SW_EXPECT_FALSE( sw::ContainerWrapperOf<SetWrapperT>::kInstance.allowsInPlaceElementWrite() );
}

/**
 * @brief [ReflectionPropertyRoleTest] State 줄은 모두 실릴 길이 있다 — 손 처리기 목록(`hasStateHandHandler`)의 줄은 State 이고 Layout 이 none 이며, 시각(ticks)은 State 가 아니다
 * @details 손 처리기 목록은 하나다. 상태 직렬화 · 상태 해시 · 테스트 값 바꾸기가 같은 목록을 보고, `ReflectedValue.cpp` 가 줄마다 `isStateCarried` 를 컴파일 때 본다.
 */
SW_TEST_CASE( ReflectionPropertyRoleTest, StateRowsHaveOneHandHandlerList )
{
    for ( size_t index = 0; index < static_cast<size_t>( sw::ReflectBuiltinIndex::kCount ); ++index )
    {
        const sw::ReflectBuiltinIndex  builtinIndex = static_cast<sw::ReflectBuiltinIndex>( index );
        const sw::ReflectBuiltinTraits traits       = sw::ReflectBuiltinTraitTable::get( builtinIndex );
        const sw::hashed_string&       typeName     = sw::ReflectBuiltinInfo::getBuiltinTypeName( builtinIndex );
        SW_EXPECT_TRUE_MSG( sw::ReflectBuiltinTraitTable::isStateCarried( builtinIndex ), typeName.c_str() );
        if ( ReflectBuiltinTraitTableTestAccess::hasStateHandHandler( builtinIndex ) )
            SW_EXPECT_TRUE_MSG( traits.hasRole( sw::ReflectBuiltinRole::State ) && traits._layout == sw::ReflectBuiltinLayout::None, typeName.c_str() );
        if ( traits._layout == sw::ReflectBuiltinLayout::Ticks )
            SW_EXPECT_FALSE_MSG( traits.hasRole( sw::ReflectBuiltinRole::State ), typeName.c_str() );
    }
}

/**
 * @brief [ReflectionPropertyRoleTest] 핸들 칸도 세이브가 쓴다 — 대상의 고정 지역 id · 키 해시로 적혀 다른 실행에서도 같은 대상을 찾는다(감사 A-2, ObjectStateSerializerTest.HandleToMissingComponentSurvivesBinarySaveRoundTrip)
 */
SW_TEST_CASE( ReflectionPropertyRoleTest, HandlesAreSavedByStableKey )
{
    const sw::PropertyInfo handleProp( sw::hashed_string( "_target" ), sw::hashed_string( "GameObjectHandle" ), 0 );
    const sw::PropertyInfo handleListProp( sw::hashed_string( "_listTarget" ), sw::hashed_string( "vector" ), 0, true, sw::ContainerCategory::Sequence,
                                           sw::hashed_string( "ComponentHandle" ) );

    const sw::TypeInfo* pOwner = sw::AnyValueSubject::StaticType(); // SaveGame 칸이 없는 타입 — 세이브가 모든 칸을 쓴다
    SW_REQUIRE_NOT_NULL( pOwner );
    const sw::SerializeContext saveContext = makeSaveContext();
    SW_EXPECT_TRUE( sw::PropertySerializer::shouldSerializeProperty( *pOwner, handleProp, saveContext ) );
    SW_EXPECT_TRUE( sw::PropertySerializer::shouldSerializeProperty( *pOwner, handleListProp, saveContext ) );
}

/**
 * @brief [ReflectionPropertyRoleTest] 핸들은 내장 표가 아니라 값 형식(`REFLECT( Value )`)으로 실린다. 오브젝트 핸들만 상태 해시를 내고, 컴포넌트 핸들을 상태 칸에 두면 해시가 멈춘다
 * @details 보통의 반사 구조체로 올리면 칸이 0 개라 상태 해시에서 조용히 빠진다.
 */
SW_TEST_CASE( ReflectionPropertyRoleTest, HandlesAreValueTypes )
{
    const sw::TypeRegistry&        registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::PropertyInfo         objectProp( sw::hashed_string( "_target" ), sw::hashed_string( "GameObjectHandle" ), 0 );
    const sw::PropertyInfo         componentProp( sw::hashed_string( "_component" ), sw::hashed_string( "ComponentHandle" ), 0 );
    const sw::ReflectValueTypeInfo objectFacts    = objectProp.resolveValueTypes( registry );
    const sw::ReflectValueTypeInfo componentFacts = componentProp.resolveValueTypes( registry );
    SW_REQUIRE_TRUE( objectFacts.classify() == sw::ReflectValueType::ValueOps && componentFacts.classify() == sw::ReflectValueType::ValueOps );
    SW_EXPECT_TRUE( objectFacts._pType->_pValueOps->_pHashState != nullptr );
    SW_EXPECT_TRUE( componentFacts._pType->_pValueOps->_pHashState == nullptr );
}

SW_TEST_FILE_END()
