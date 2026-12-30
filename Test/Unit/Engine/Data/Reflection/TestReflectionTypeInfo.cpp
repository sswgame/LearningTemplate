#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/DynamicBitset.h"
#include "Core/Container/string.h"
#include "Core/Math/VectorMath.h"
#include "Core/ReflectionSchema/ReflectUnit.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Data/Serialization/Serializer/ReflectedAny.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyHandle.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionInvoke.h"
#include "Foundation/Reflection/TypeDesc.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Engine/Data/Reflection/ReflectionTestSamples.h"
#include "Unit/Engine/Data/Reflection/ScopedTestModule.h"
#include "Unit/Engine/Data/Reflection/TypeInfoTestAccess.h"
#include "Unit/Engine/Data/Reflection/TypeRegistryTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    /** @struct FunctionInfoTestAccess @brief `FunctionInfo` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FunctionInfoTestAccess
    {
        static const string* findCustomMeta( const FunctionInfo& self, const hashed_string& key )
        {
            return self._metadata->getEditor()._customMeta.find( key );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestReflectionTypeInfo )
using namespace sw;

namespace
{
    /** @struct PropertyInfoTestAccess @brief `PropertyInfo` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PropertyInfoTestAccess
    {
        static constexpr const utf8* kResolveBitField = "resolveBitField";

        static bool resolveBitField( PropertyInfo& self, size_t ownerSize, PropertySetBitFunction pSetBit ) { return test::ReflectedMethod<bool( size_t, PropertySetBitFunction )>::call( self, kResolveBitField, ownerSize, pSetBit ); }
    };

    /** @struct ReflectedAnyTestAccess @brief `ReflectedAny` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ReflectedAnyTestAccess
    {
        static constexpr const utf8* kMakeFrom   = "makeFrom";
        static constexpr const utf8* kTryGetFrom = "tryGetFrom";

        template <typename T>
        static ReflectedAny make( const T& value )
        {
            static_assert( HasStaticType_v<T>, "ReflectedAny::make<T> needs a REFLECT type with REFLECT_BODY()" );
            const TypeInfo* pInfo = T::StaticType();
            if ( pInfo == nullptr )
                return ReflectedAny{};
            return test::ReflectedMethod<ReflectedAny( const TypeInfo&, const void* )>::callStatic<ReflectedAny>( kMakeFrom, *pInfo, &value );
        }

        template <typename T>
        static bool tryGet( const ReflectedAny& self, T& outValue )
        {
            static_assert( HasStaticType_v<T>, "ReflectedAny::tryGet<T> needs a REFLECT type with REFLECT_BODY()" );
            const TypeInfo* pInfo = T::StaticType();
            if ( pInfo == nullptr )
                return false;
            return test::ReflectedMethod<bool( const TypeInfo&, void* )>::call( self, kTryGetFrom, *pInfo, &outValue );
        }
    };

    /** @struct EnumInfoTestAccess @brief `EnumInfo` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EnumInfoTestAccess
    {
        static const string* findCustomMeta( const EnumInfo& self, const hashed_string& key )
        {
            return self._pEditor != nullptr ? self._pEditor->_customMeta.find( key ) : nullptr;
        }
    };
} // namespace

// 리플렉션 데이터 모델 — TypeInfo · TypeRegistry · PropertyInfo · 메타데이터.
/**
 * @brief [ReflectionTypeRegistryTest] 등록된 클래스 조회
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, FindRegisteredClass )
{
    const sw::TypeInfo* pInfo =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::DummySubject" ) );

    SW_EXPECT_TRUE( pInfo != nullptr );
    if ( pInfo == nullptr )
        return;

    SW_EXPECT_EQUAL( sw::string( "DummySubject" ), sw::string( pInfo->_name.c_str() ) );
    SW_EXPECT_EQUAL( sizeof( sw::DummySubject ), pInfo->_size );
}

/**
 * @brief [ReflectionTypeRegistryTest] ReflectedAny 의 형식 붙은 make · tryGet 은 `StaticType()` 으로 형식을 찾아 값을 왕복한다
 * @details 예전에는 .gen.cpp 안의 `ReflectTypeTraits<T>` 특수화로 찾아 다른 번역 단위(이 테스트)에서는 빈 값 · false 였다. 리플렉트 형식이 아닌 T 는 이제 컴파일 오류다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, ReflectedAnyRoundTripThroughStaticType )
{
    sw::SampleTestSubject source;
    source._hp                 = 42;
    source._name               = "Copied";
    const sw::ReflectedAny any = ReflectedAnyTestAccess::make( source );
    SW_EXPECT_FALSE( any.empty() );
    SW_EXPECT_EQUAL( sw::string( "sw::SampleTestSubject" ), sw::string( any._typeFullyQualifiedName.c_str() ) );

    sw::SampleTestSubject restored;
    restored._hp   = 0;
    restored._name = "";
    SW_EXPECT_TRUE( ReflectedAnyTestAccess::tryGet( any, restored ) );
    SW_EXPECT_EQUAL( 42, restored._hp );
    SW_EXPECT_EQUAL( sw::string( "Copied" ), restored._name );
}

// `StaticType()` 의 놓친 경로가 찾는 이름은 컴파일러 시그니처에서 자른 것이라 정규 이름과 같아야 한다. 이름 없는 이름공간 마디는 파서 정규 이름처럼 빠진다.
static_assert( sw::SampleTestSubject::swStaticTypeName().isSame( "sw::SampleTestSubject" ), "REFLECT_BODY name must equal the fully qualified name" );
static_assert( sw::ReflectTypeName{ "static sw::ReflectTypeName sw::(anonymous namespace)::Outer::Inner::swStaticTypeName()" }.isSame( "sw::Outer::Inner" ),
               "anonymous namespace scopes are skipped like the parser's fully qualified name" );
// `ReflectTypeName::typeFullyQualifiedName<E>` 은 같은 자르기를 템플릿 인자(`[E = …]`)에 쓴다 — 시그니처 꼴이 다르면 빈 이름이 아니라 컴파일 오류다. clang-cl · clang 이 같은 꼴을 준다.
static_assert( sw::ReflectTypeName::fromTemplateArgument( "sw::hashed_string sw::typeFullyQualifiedName() [E = sw::SampleStatus]" ).isSame( "sw::SampleStatus" ), "template argument name" );
static_assert( sw::ReflectTypeName::fromTemplateArgument( "sw::hashed_string sw::typeFullyQualifiedName() [E = sw::Box<sw::(anonymous namespace)::Hidden>]" ).isSame( "sw::Box<sw::Hidden>" ),
               "anonymous namespace scopes inside template arguments are skipped too" );
static_assert( sw::ReflectTypeName::fromTemplateArgument( "sw::hashed_string sw::typeFullyQualifiedName() [E = sw::Delegate<void (int)>]" ).isSame( "sw::Delegate<void (int)>" ),
               "function types inside template arguments stay whole - two delegates must not share a name" );

/**
 * @brief [ReflectionTypeRegistryTest] `ReflectTypeName::typeFullyQualifiedName<E>` 은 파서 정규 이름과 같은 이름이고, 레지스트리가 그 이름으로 형식을 찾는다
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, TypeFullyQualifiedNameMatchesTheParserName )
{
    SW_EXPECT_TRUE( sw::ReflectTypeName::typeFullyQualifiedName<sw::SampleStatus>() == sw::hashed_string( "sw::SampleStatus" ) );
    SW_EXPECT_TRUE( sw::ReflectTypeName::typeFullyQualifiedName<sw::SampleTestSubject>() == sw::hashed_string( "sw::SampleTestSubject" ) );
    SW_EXPECT_NOT_NULL( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::ReflectTypeName::typeFullyQualifiedName<sw::SampleTestSubject>() ) );
}

/**
 * @brief [ReflectionTypeRegistryTest] 없는 클래스는 null
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, FindNonExistentClass )
{
    const sw::TypeInfo* pInfo =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::NotExist" ) );

    SW_EXPECT_TRUE( pInfo == nullptr );
}

/**
 * @brief ReflectBuiltins.gen.cpp 의 primitive TypeInfo (canonical 이름)
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, PrimitiveBuiltins )
{
    const sw::TypeInfo* pI32 = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "int32" ) );
    SW_REQUIRE_NOT_NULL( pI32 );
    SW_EXPECT_TRUE( pI32->isPrimitive() );
    SW_EXPECT_EQUAL( sizeof( int32 ), pI32->_size );
    SW_EXPECT_FALSE( pI32->canConstruct() );

    const sw::TypeInfo* pF32 = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "float32" ) );
    SW_REQUIRE_NOT_NULL( pF32 );
    SW_EXPECT_TRUE( pF32->isPrimitive() );

    const sw::TypeInfo* pStr = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "string" ) );
    SW_REQUIRE_NOT_NULL( pStr );
    SW_EXPECT_TRUE( pStr->isPrimitive() );
    SW_EXPECT_EQUAL( sizeof( sw::string ), pStr->_size );

    // ReflectBuiltins 별칭 → canonical TypeInfo (직렬화 핸들러 resolve 용).
    const sw::TypeInfo* pViaInt = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "int32" ) );
    SW_REQUIRE_NOT_NULL( pViaInt );
    SW_EXPECT_EQUAL( pI32->_typeID, pViaInt->_typeID );
    SW_EXPECT_TRUE( pViaInt->_name == sw::hashed_string( "int32" ) );
}

/**
 * @brief [ReflectionTypeInfoTest] 프로퍼티 개수
 */
SW_TEST_CASE( ReflectionTypeInfoTest, PropertyCount )
{
    const sw::TypeInfo* pInfo =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::DummySubject" ) );
    SW_EXPECT_TRUE( pInfo != nullptr );
    if ( pInfo == nullptr )
        return;

    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( pInfo->_listProperty.size() ) );
}

/**
 * @brief [ReflectionTypeInfoTest] 존재하는 프로퍼티 조회
 */
SW_TEST_CASE( ReflectionTypeInfoTest, FindExistingProperty )
{
    const sw::TypeInfo* pInfo =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::DummySubject" ) );
    SW_EXPECT_TRUE( pInfo != nullptr );
    if ( pInfo == nullptr )
        return;

    const sw::PropertyInfo* pProp = pInfo->findProperty( sw::hashed_string( "_hp" ) );
    SW_EXPECT_TRUE( pProp != nullptr );
    if ( pProp == nullptr )
        return;

    SW_EXPECT_EQUAL( sw::string( "_hp" ), sw::string( pProp->_name.c_str() ) );
    SW_EXPECT_EQUAL( sw::string( "int32" ), sw::string( pProp->_typeName.c_str() ) );
    SW_EXPECT_FALSE( pProp->_bIsContainer );
}

/**
 * @brief [ReflectionTypeInfoTest] 메타데이터 상자는 값 의미다 — 프로퍼티를 복사한 뒤 한쪽 메타데이터를 고쳐도 다른 쪽은 그대로이고, 이동 대입은 값을 옮긴다.
 */
SW_TEST_CASE( ReflectionTypeInfoTest, MetadataBoxCopiesByValue )
{
    sw::PropertyInfo original;
    original._metadata.edit()._itemElement = "7";
    sw::PropertyInfo copy                  = original;
    copy._metadata.edit()._itemElement     = "9";
    SW_EXPECT_EQUAL( sw::string( "7" ), original._metadata->_itemElement );
    SW_EXPECT_EQUAL( sw::string( "9" ), copy._metadata->_itemElement );

    sw::PropertyInfo moved;
    moved = std::move( copy );
    SW_EXPECT_EQUAL( sw::string( "9" ), moved._metadata->_itemElement );
    copy = original; // 이동한 뒤의 원본은 대입으로 다시 쓸 수 있다
    SW_EXPECT_EQUAL( sw::string( "7" ), copy._metadata->_itemElement );

    sw::vector<sw::PropertyInfo> listProperty;
    for ( int32 index = 0; index < 32; ++index )
    {
        listProperty.push_back( original ); // 다시 잡을 때 이동 생성으로 옮겨도 메타데이터가 남는다
    }
    SW_EXPECT_EQUAL( sw::string( "7" ), listProperty.front()._metadata->_itemElement );
}

/**
 * @brief [ReflectionTypeInfoTest] 서술자 표(`PropertyDesc`)로 지은 프로퍼티 — 적은 것이 없는 메타데이터는 공유 기본값(힙 없음)이고, 고치면 제 사본을 짓는다.
 */
SW_TEST_CASE( ReflectionTypeInfoTest, PropertyDescTableSharesDefaultMetadata )
{
    static constexpr const utf8*                    kAlias[] = { "oldValue" };
    static constexpr sw::PropertyDesc::BindingDesc  kBinding{ nullptr, kAlias, nullptr, nullptr, nullptr, 0, nullptr, 1u };
    static constexpr sw::PropertyDesc::MetadataDesc kMeta{ { sw::PropertyMetadataFlag::NoSave } };
    static constexpr sw::PropertyDesc               kArrProperty[] = {
        { "value", "int32", 4u, nullptr, nullptr, &kBinding },
        { "flagged", "bool", 8u, &kMeta },
    };
    const sw::TypeInfo info{ sw::TypeDesc::makePrimitive( "DescTableTest", "DescTableTestModule", 16 ).withProperties( kArrProperty ) };
    SW_REQUIRE_EQUAL( size_t{ 2 }, info._listProperty.size() );

    const sw::PropertyInfo& plain   = info._listProperty[0];
    const sw::PropertyInfo& flagged = info._listProperty[1];
    SW_EXPECT_TRUE( plain.matchesName( sw::hashed_string( "oldValue" ) ) );
    SW_EXPECT_EQUAL( sw::hashed_string( "value" ).getHash(), plain.getNameHash() );
    SW_EXPECT_EQUAL( size_t{ 4 }, plain.getOffset() );
    SW_EXPECT_TRUE( flagged._metadata->hasFlag( sw::PropertyMetadataFlag::NoSave ) );

    const sw::PropertyInfo other;
    SW_EXPECT_TRUE( &*plain._metadata == &*other._metadata ); // 둘 다 공유 기본값
    SW_EXPECT_TRUE( &*flagged._metadata != &*other._metadata );

    sw::PropertyInfo copy = plain;
    copy._metadata.edit()._flags |= sw::PropertyMetadataFlag::NoSave; // 고치는 쪽만 제 사본을 짓는다
    SW_EXPECT_TRUE( plain._metadata->hasFlag( sw::PropertyMetadataFlag::NoSave ) == false );
    SW_EXPECT_TRUE( copy._metadata->hasFlag( sw::PropertyMetadataFlag::NoSave ) );
}

/**
 * @brief [ReflectionTypeInfoTest] 개발 구성 칸 표(`withDevProperties`)는 병합 목록에 들지 않고 `requireCodeProperty` 만 찾는다 — 일반 칸이 같은 이름이면 일반 칸이 이긴다.
 */
SW_TEST_CASE( ReflectionTypeInfoTest, DevPropertiesAreFoundOnlyByRequireProperty )
{
    static constexpr sw::PropertyDesc::MetadataDesc kMeta{ { sw::PropertyMetadataFlag::NoSave } };
    static constexpr sw::PropertyDesc               kArrProperty[] = {
        { "value", "int32", 0u }
    };
    static constexpr sw::PropertyDesc kArrDevProperty[] = {
        {"cache", "int32", 4u, &kMeta},
        {"value", "int32", 8u, &kMeta},
    };
    const sw::TypeInfo info{ sw::TypeDesc::makePrimitive( "DevTableTest", "DevTableTestModule", 16 ).withProperties( kArrProperty ).withDevProperties( kArrDevProperty ) };
    SW_EXPECT_EQUAL( size_t{ 1 }, info.getProperties().size() );
    SW_EXPECT_NULL( info.findProperty( sw::hashed_string( "cache" ) ) );
    SW_EXPECT_EQUAL( size_t{ 4 }, info.requireCodeProperty( sw::hashed_string( "cache" ) ).getOffset() );
    SW_EXPECT_EQUAL( size_t{ 0 }, info.requireCodeProperty( sw::hashed_string( "value" ) ).getOffset() );
}

/**
 * @brief [ReflectionTypeInfoTest] 상수 메타데이터 표(`PropertyDesc::MetadataDesc`)가 플래그 · 범위 · 글 칸 · 단위를 그 칸에만 넣는다
 */
SW_TEST_CASE( ReflectionTypeInfoTest, PropertyMetadataDescFillsItsColumns )
{
    static constexpr sw::PropertyDesc::MetadataDesc::Text kText[] = {
        {&sw::PropertyMetadata::_itemElement,  "node"},
        {  &sw::PropertyMetadata::_assetType, "Atlas"},
        {  &sw::PropertyMetadata::_repNotify, "onRep"},
    };
    static constexpr sw::PropertyDesc::MetadataDesc kDesc{ { sw::PropertyMetadataFlag::HasMinRange | sw::PropertyMetadataFlag::Replicated, 2.0f, 1.0f, sw::ReflectUnitType::None, 12u }, kText, 3u };
    sw::PropertyMetadata                            metadata;
    kDesc.applyTo( metadata );
    SW_EXPECT_TRUE( metadata.hasFlag( sw::PropertyMetadataFlag::HasMinRange ) );
    SW_EXPECT_TRUE( metadata.hasFlag( sw::PropertyMetadataFlag::HasMaxRange ) == false );
    SW_EXPECT_TRUE( metadata.hasFlag( sw::PropertyMetadataFlag::Replicated ) );
    SW_EXPECT_TRUE( metadata.hasFlag( sw::PropertyMetadataFlag::NoSave ) == false );
    SW_EXPECT_EQUAL( 2.0f, metadata._minRange );
    SW_EXPECT_EQUAL( 1.0f, metadata._maxRange );
    SW_EXPECT_EQUAL( 12u, metadata._maxCount );
    SW_EXPECT_EQUAL( sw::string( "node" ), metadata._itemElement );
    SW_EXPECT_EQUAL( sw::string( "Atlas" ), metadata._assetType );
    SW_EXPECT_TRUE( metadata._repNotify == sw::hashed_string( "onRep" ) );
    SW_EXPECT_TRUE( metadata._nameSource.empty() );
    SW_EXPECT_TRUE( metadata._pEditCondition == nullptr );
}

/**
 * @brief [ReflectionTypeInfoTest] 중첩 컨테이너 표에서 지은 단계는 프로퍼티가 들고 사본끼리 나눈다 — 원본이 사라져도 사본의 단계 사슬이 산다
 */
SW_TEST_CASE( ReflectionTypeInfoTest, NestedContainerDescOwnsItsLevels )
{
    static constexpr sw::NestedContainerDesc kInner{ sw::ContainerCategory::Sequence, "vector", "int32", "", nullptr, nullptr };
    static constexpr sw::NestedContainerDesc kOuter{ sw::ContainerCategory::Sequence, "vector", "vector<int32>", "", nullptr, &kInner };
    static constexpr sw::PropertyDesc        kDesc{ "_grid", "vector<vector<int32>>", 0u, nullptr, &kOuter };

    sw::PropertyInfo copy;
    {
        const sw::PropertyInfo original{ kDesc };
        copy = original;
    }
    SW_EXPECT_TRUE( copy._bIsContainer == SW_TRUE );
    SW_EXPECT_TRUE( copy._container._category == sw::ContainerCategory::Sequence );
    SW_EXPECT_TRUE( copy._container._typeName == sw::hashed_string( "vector" ) );
    SW_EXPECT_TRUE( copy._container._keyTypeName.empty() );
    SW_EXPECT_TRUE( copy._container._elementTypeName == sw::hashed_string( "vector<int32>" ) );
    SW_REQUIRE_NOT_NULL( copy._container._pElementNested );
    SW_EXPECT_TRUE( copy._container._pElementNested->_elementTypeName == sw::hashed_string( "int32" ) );
    SW_EXPECT_TRUE( copy._container._pElementNested->_pElementNested == nullptr );
    // 맨 바깥 단계의 묶음은 사본이 나눠 든 묶음을 가리킨다 — 원본이 사라져도 같은 자리다
    SW_EXPECT_TRUE( copy._container._pElementBinding == copy.findElementBinding() );
    SW_EXPECT_TRUE( copy._container._pKeyBinding == ( copy._pValueBindings != nullptr ? &copy._pValueBindings->_key : nullptr ) );
}

/**
 * @brief [ReflectionTypeInfoTest] 프로퍼티 메타데이터
 */
SW_TEST_CASE( ReflectionTypeInfoTest, PropertyMetadataSupport )
{
    sw::PropertyInfo           prop;
    sw::PropertyEditorMetadata editor; // 에디터 메타데이터는 옆 표다 — 런타임 메타데이터는 포인터로만 가리킨다(`PropertyEditorMetadata.h`)
    editor._category                = "Rendering";
    editor._displayName             = "Light Intensity";
    editor._tooltip                 = "Controls light intensity";
    prop._metadata.edit()._pEditor  = &editor;
    prop._metadata.edit()._minRange = 0.0f;
    prop._metadata.edit()._maxRange = 100.0f;
    prop._metadata.edit()._flags |= sw::PropertyMetadataFlag::HasMinRange;
    prop._metadata.edit()._flags |= sw::PropertyMetadataFlag::HasMaxRange;
    prop._metadata.edit()._flags |= sw::PropertyMetadataFlag::ReadOnly;

    SW_EXPECT_EQUAL( sw::string( "Rendering" ), prop._metadata->getEditor()._category );
    SW_EXPECT_EQUAL( sw::string( "Light Intensity" ), prop._metadata->getEditor()._displayName );
    SW_EXPECT_EQUAL( sw::string( "Controls light intensity" ), prop._metadata->getEditor()._tooltip );
    SW_EXPECT_NEAR( 0.0f, prop._metadata->_minRange, 1e-4f );
    SW_EXPECT_NEAR( 100.0f, prop._metadata->_maxRange, 1e-4f );
    SW_EXPECT_TRUE( prop._metadata->hasFlag( sw::PropertyMetadataFlag::HasMinRange ) && prop._metadata->hasFlag( sw::PropertyMetadataFlag::HasMaxRange ) );
    SW_EXPECT_TRUE( prop._metadata->hasFlag( sw::PropertyMetadataFlag::ReadOnly ) );
}

/**
 * @brief [ReflectionTypeInfoTest] 없는 프로퍼티는 null
 */
SW_TEST_CASE( ReflectionTypeInfoTest, FindNonExistentProperty )
{
    const sw::TypeInfo* pInfo =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::DummySubject" ) );
    SW_EXPECT_TRUE( pInfo != nullptr );
    if ( pInfo == nullptr )
        return;

    const sw::PropertyInfo* pProp = pInfo->findProperty( sw::hashed_string( "_notExist" ) );
    SW_EXPECT_TRUE( pProp == nullptr );
}

/**
 * @brief [ReflectionTypeInfoTest] isA 동일 타입
 */
SW_TEST_CASE( ReflectionTypeInfoTest, IsA_SameType )
{
    const sw::TypeInfo* pInfo =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::DummySubject" ) );
    SW_EXPECT_TRUE( pInfo != nullptr );
    if ( pInfo == nullptr )
        return;

    SW_EXPECT_TRUE( pInfo->isDerivedFrom( sw::hashed_string( "sw::DummySubject" ) ) );
}

/**
 * @brief [ReflectionTypeInfoTest] isA 부모 타입
 */
SW_TEST_CASE( ReflectionTypeInfoTest, IsA_ParentType )
{
    const sw::TypeInfo* pInfo =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::DummySubject" ) );
    SW_EXPECT_TRUE( pInfo != nullptr );
    if ( pInfo == nullptr )
        return;

    SW_EXPECT_TRUE( pInfo->isDerivedFrom( sw::hashed_string( "sw::DummyBase" ) ) );
}

/**
 * @brief [ReflectionTypeInfoTest] isA 무관 타입
 */
SW_TEST_CASE( ReflectionTypeInfoTest, IsA_UnrelatedType )
{
    const sw::TypeInfo* pInfo =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::DummySubject" ) );
    SW_EXPECT_TRUE( pInfo != nullptr );
    if ( pInfo == nullptr )
        return;

    SW_EXPECT_FALSE( pInfo->isDerivedFrom( sw::hashed_string( "sw::UnrelatedType" ) ) );
}

/**
 * @brief [ReflectionPropertyInfoTest] 오프셋 정확성
 */
SW_TEST_CASE( ReflectionPropertyInfoTest, OffsetCorrectness )
{
    const sw::TypeInfo* pInfo =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::DummySubject" ) );
    SW_EXPECT_TRUE( pInfo != nullptr );
    if ( pInfo == nullptr )
        return;

    const sw::PropertyInfo* pHpProp    = pInfo->findProperty( sw::hashed_string( "_hp" ) );
    const sw::PropertyInfo* pNameProp  = pInfo->findProperty( sw::hashed_string( "_name" ) );
    const sw::PropertyInfo* pSpeedProp = pInfo->findProperty( sw::hashed_string( "_speed" ) );

    SW_EXPECT_TRUE( pHpProp != nullptr );
    SW_EXPECT_TRUE( pNameProp != nullptr );
    SW_EXPECT_TRUE( pSpeedProp != nullptr );

    if ( pHpProp != nullptr )
        SW_EXPECT_EQUAL( SW_OFFSET_OF( sw::DummySubject, _hp ), pHpProp->getOffset() );

    if ( pNameProp != nullptr )
        SW_EXPECT_EQUAL( SW_OFFSET_OF( sw::DummySubject, _name ), pNameProp->getOffset() );

    if ( pSpeedProp != nullptr )
        SW_EXPECT_EQUAL( SW_OFFSET_OF( sw::DummySubject, _speed ), pSpeedProp->getOffset() );
}

/**
 * @brief [ReflectionPropertyInfoTest] getValuePointer
 */
SW_TEST_CASE( ReflectionPropertyInfoTest, GetValuePointer )
{
    const sw::TypeInfo* pInfo =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::DummySubject" ) );
    SW_EXPECT_TRUE( pInfo != nullptr );
    if ( pInfo == nullptr )
        return;

    sw::DummySubject subject;
    subject._hp = 42;

    const sw::PropertyInfo* pHpProp = pInfo->findProperty( sw::hashed_string( "_hp" ) );
    SW_EXPECT_TRUE( pHpProp != nullptr );
    if ( pHpProp == nullptr )
        return;

    const int32* pHpPointer = pHpProp->getValuePointer<int32>( &subject );
    SW_REQUIRE_NOT_NULL( pHpPointer );
    SW_EXPECT_EQUAL( 42, *pHpPointer );
}

/**
 * @brief [ReflectionPropertyInfoTest] 지정자 플래그(`PROPERTY( ChildElement )`)는 그 칸의 메타데이터에만 켜진다
 * @details 생성기가 표의 멤버 이름(`_bChildElement`)으로 플래그(`ChildElement`)를 지어 싣는다. 결함이면 자식 원소 칸이 속성으로 읽히거나 속성 칸이 자식 원소로 읽힌다.
 */
SW_TEST_CASE( ReflectionPropertyInfoTest, AnnotationFlagMarksOnlyTheMarkedField )
{
    const sw::TypeInfo* pInfo = sw::ElementRowSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pInfo );
    const sw::PropertyInfo* pTags  = pInfo->findProperty( sw::hashed_string( "tags" ) );
    const sw::PropertyInfo* pCount = pInfo->findProperty( sw::hashed_string( "_count" ) );
    SW_REQUIRE_NOT_NULL( pTags );
    SW_REQUIRE_NOT_NULL( pCount );
    SW_EXPECT_TRUE( pTags->_metadata->hasFlag( sw::PropertyMetadataFlag::ChildElement ) );
    SW_EXPECT_TRUE( pCount->_metadata->hasFlag( sw::PropertyMetadataFlag::ChildElement ) == false );
}

/**
 * @brief [ReflectionPropertyInfoTest] setValue
 */
SW_TEST_CASE( ReflectionPropertyInfoTest, SetValue )
{
    const sw::TypeInfo* pInfo =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::DummySubject" ) );
    SW_EXPECT_TRUE( pInfo != nullptr );
    if ( pInfo == nullptr )
        return;

    sw::DummySubject subject;
    subject._hp = 0;

    const sw::PropertyInfo* pHpProp = pInfo->findProperty( sw::hashed_string( "_hp" ) );
    SW_EXPECT_TRUE( pHpProp != nullptr );
    if ( pHpProp == nullptr )
        return;

    pHpProp->setValue<int32>( &subject, 999 );
    SW_EXPECT_EQUAL( 999, subject._hp );
}

/**
 * @brief [ReflectionPropertyInfoTest] setValue 중복 쓰기 없음
 */
SW_TEST_CASE( ReflectionPropertyInfoTest, SetValue_NoDuplicateWrite )
{
    const sw::TypeInfo* pInfo =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::DummySubject" ) );
    SW_EXPECT_TRUE( pInfo != nullptr );
    if ( pInfo == nullptr )
        return;

    sw::DummySubject subject;
    subject._hp = 100;

    const sw::PropertyInfo* pHpProp = pInfo->findProperty( sw::hashed_string( "_hp" ) );
    SW_EXPECT_TRUE( pHpProp != nullptr );
    if ( pHpProp == nullptr )
        return;

    pHpProp->setValue<int32>( &subject, 100 );
    SW_EXPECT_EQUAL( 100, subject._hp );
}

/**
 * @brief [ReflectionTypeRegistryTest] REFLECT(Alias) / ENUM(Alias) codegen 등록. 지운 필드 · 타입 이름(`RemovedField` · `RemovedType`)도 생성 코드가 싣는다
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, TypeAndEnumAliasLookup )
{
    const sw::TypeInfo* pCanonical =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::RenameCompatSubject" ) );
    SW_REQUIRE_NOT_NULL( pCanonical );

    const sw::TypeInfo* pViaAlias =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::LegacyRenameSubject" ) );
    SW_REQUIRE_NOT_NULL( pViaAlias );
    SW_EXPECT_EQUAL( pCanonical->_typeID, pViaAlias->_typeID );
    SW_EXPECT_TRUE( pViaAlias->_fullyQualifiedName == sw::hashed_string( "sw::RenameCompatSubject" ) );
    SW_EXPECT_TRUE( ( pCanonical->_listRemovedProperty == sw::vector<sw::hashed_string>{ sw::hashed_string( "_mana" ), sw::hashed_string( "_stamina" ) } ) );

    const sw::EnumInfo* pEnumCanonical =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findEnum( sw::hashed_string( "sw::SampleStatus" ) );
    SW_REQUIRE_NOT_NULL( pEnumCanonical );
    const sw::EnumInfo* pEnumAlias =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findEnum( sw::hashed_string( "sw::LegacySampleStatus" ) );
    SW_REQUIRE_NOT_NULL( pEnumAlias );
    SW_EXPECT_TRUE( pEnumAlias->_fullyQualifiedName == sw::hashed_string( "sw::SampleStatus" ) );

    // enumerator ValueAlias: OldIdle → Idle 값
    int64 canonicalValue{ -1 };
    int64 aliasValue{ -2 };
    SW_EXPECT_TRUE( pEnumCanonical->tryParseText( "Idle", canonicalValue ) && pEnumCanonical->tryParseText( "OldIdle", aliasValue ) );
    SW_EXPECT_EQUAL( canonicalValue, aliasValue );
    SW_EXPECT_TRUE( pEnumCanonical->tryParseText( "Moving", canonicalValue ) && pEnumCanonical->tryParseText( "OldMoving", aliasValue ) );
    SW_EXPECT_EQUAL( canonicalValue, aliasValue );
}

/**
 * @brief [ReflectionTypeInfoTest] PropertyInfo 이름 매칭
 */
SW_TEST_CASE( ReflectionTypeInfoTest, PropertyInfoMatchesName )
{
    sw::PropertyInfo prop;
    prop._name      = sw::hashed_string( "_currentHp" );
    prop._listAlias = { sw::hashed_string( "hp" ), sw::hashed_string( "HitPoints" ) };

    SW_EXPECT_TRUE( prop.matchesName( sw::hashed_string( "_currentHp" ) ) );
    SW_EXPECT_TRUE( prop.matchesName( sw::hashed_string( "hp" ) ) );
    SW_EXPECT_TRUE( prop.matchesName( sw::hashed_string( "HitPoints" ) ) );
    SW_EXPECT_FALSE( prop.matchesName( sw::hashed_string( "mana" ) ) );
}

/**
 * @brief [ReflectionTypeInfoTest] `forEachMethod` 는 이 타입에 적힌 메서드를 선언 순서로 한 번씩 넘긴다 — 메서드가 없으면 부르지 않는다
 */
SW_TEST_CASE( ReflectionTypeInfoTest, ForEachMethodVisitsDeclaredOrder )
{
    sw::TypeInfo empty;
    uint32       emptyCount = 0;
    empty.forEachMethod( [&]( const sw::FunctionInfo& )
    {
        ++emptyCount;
    }, sw::TypeInfo::Scope::Own );
    SW_EXPECT_EQUAL( 0u, emptyCount );

    sw::TypeInfo info;
    for ( const utf8* pName : { "addScore", "resetScore" } )
    {
        sw::FunctionInfo method;
        method._name     = pName;
        method._hashName = sw::hashed_string( pName );
        info._listMethod.push_back( method );
    }
    sw::vector<sw::hashed_string> listVisited;
    info.forEachMethod( [&]( const sw::FunctionInfo& method )
    {
        listVisited.push_back( method._hashName );
    }, sw::TypeInfo::Scope::Own );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listVisited.size() );
    SW_EXPECT_TRUE( listVisited[0] == sw::hashed_string( "addScore" ) );
    SW_EXPECT_TRUE( listVisited[1] == sw::hashed_string( "resetScore" ) );
}

/**
 * @brief [ReflectionTypeRegistryTest] 서술자로 등록한 타입은 옛 이름으로도 찾고, `forEachMethod` 는 기반부터 한 번씩 · 파생이 다시 선언한 것은 파생 것만 넘긴다
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, RegisterTypeDescAliasesAndInheritedMethods )
{
    const sw::test::ScopedTestModule scopedModule( "TestTypeDesc" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();

    static constexpr sw::FunctionDesc::InvokeFunction kInvoke = []( void*, const sw::TaskArgs& )
    { return sw::TaskValue{}; };
    static constexpr sw::FunctionDesc kArrBaseMethod[] = {
        {"stop", "stop", "void", nullptr, nullptr, 0u, kInvoke},
        {"play", "play", "void", nullptr, nullptr, 0u, kInvoke},
    };
    static constexpr sw::FunctionDesc kArrDerivedMethod[] = {
        { "play", "play", "void", nullptr, nullptr, 0u, kInvoke, nullptr, { sw::FunctionMetadataFlag::Const } },
        { "rewind", "rewind", "void", nullptr, nullptr, 0u, kInvoke },
    };
    static constexpr const utf8*  kArrAlias[] = { "swtest::OldDescBase" };
    static constexpr sw::TypeDesc kBase       = sw::TypeDesc{ "DescBase", "swtest::DescBase", "", "TestTypeDesc", 4 }.withMethods( kArrBaseMethod ).withAliases( kArrAlias );
    static constexpr sw::TypeDesc kDerived    = sw::TypeDesc{ "DescDerived", "swtest::DescDerived", "swtest::DescBase", "TestTypeDesc", 8 }.withMethods( kArrDerivedMethod ).withVersion( 3u );
    registry.registerType( kBase );
    registry.registerType( kDerived );

    const sw::TypeInfo* pBase    = registry.findType( sw::hashed_string( "swtest::DescBase" ) );
    const sw::TypeInfo* pDerived = registry.findType( sw::hashed_string( "swtest::DescDerived" ) );
    SW_REQUIRE_NOT_NULL( pBase );
    SW_REQUIRE_NOT_NULL( pDerived );
    SW_EXPECT_TRUE( registry.findType( sw::hashed_string( "swtest::OldDescBase" ) ) == pBase );
    SW_EXPECT_EQUAL( 3u, pDerived->_metadata->getVersion() );
    SW_EXPECT_EQUAL( size_t{ 8 }, pDerived->_size );

    sw::vector<const sw::FunctionInfo*> listVisited;
    pDerived->forEachMethod( [&listVisited]( const sw::FunctionInfo& method )
    { listVisited.push_back( &method ); } );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listVisited.size() );
    SW_EXPECT_TRUE( listVisited[0]->_hashName == sw::hashed_string( "stop" ) );
    SW_EXPECT_TRUE( listVisited[1]->_hashName == sw::hashed_string( "play" ) );
    SW_EXPECT_TRUE( listVisited[1]->_metadata->hasFlag( sw::FunctionMetadataFlag::Const ) ); // 기반 것이 아니라 파생이 다시 선언한 것
    SW_EXPECT_TRUE( listVisited[2]->_hashName == sw::hashed_string( "rewind" ) );
}

/**
 * @brief [ReflectionTypeInfoTest] 동적 메서드 호출
 */
SW_TEST_CASE( ReflectionTypeInfoTest, DynamicMethodInvoke )
{
    struct InvokableTestSubject
    {
        int32 _score{ 0 };
        void  addScore( int32 delta )
        {
            _score += delta;
        }
    } subject;

    sw::FunctionInfo funcInfo;
    funcInfo._name     = "addScore";
    funcInfo._hashName = sw::hashed_string( "addScore" );
    // 인자 타입의 갈래는 컴파일 때 정해진다 — 원격 호출 · 이벤트 배선이 부를 때마다 이름으로 찾지 않는다.
    static_assert( sw::ReflectTypeOpsOf<int32>::kOps._builtinIndex == sw::ReflectBuiltinIndex::kint32 && sw::ReflectTypeOpsOf<int32>::kOps._bEnum == SW_FALSE );
    static_assert( sw::ReflectTypeOpsOf<sw::ReflectBuiltinType>::kOps._builtinIndex == sw::ReflectBuiltinIndex::kNone && sw::ReflectTypeOpsOf<sw::ReflectBuiltinType>::kOps._bEnum == SW_TRUE );
    funcInfo._listParameter.push_back( sw::FunctionParameterInfo( "delta", "int32", &sw::ReflectTypeOpsOf<int32>::kOps ) );
    funcInfo._invoker = SW_DELEGATE_LAMBDA( sw::Delegate<sw::TaskValue( void*, const sw::TaskArgs& )>, []( void* pInvokeTarget, const sw::TaskArgs& args ) -> sw::TaskValue
    {
        static_cast<InvokableTestSubject*>( pInvokeTarget )->addScore( args.get<int32>( 0 ) );
        return sw::TaskValue{};
    } );

    sw::TypeInfo info;
    info._name               = sw::hashed_string( "InvokableTestSubject" );
    info._fullyQualifiedName = sw::hashed_string( "sw::InvokableTestSubject" );
    info._size               = sizeof( InvokableTestSubject );
    info._moduleName         = sw::hashed_string( "TestDynamicInvoke" );
    info._listMethod.push_back( funcInfo );

    const sw::test::ScopedTestModule scopedModule( "TestDynamicInvoke" );
    sw::TypeRegistryTestAccess::registerClass( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>(), info );

    // 이름으로 부르는 길은 `ReflectionInvoke::callByName` 하나다 — 인자는 인자 타입의 변환(`_pType`)을 거친다.
    const sw::TypeInfo* pRegistered = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::InvokableTestSubject" ) );
    SW_REQUIRE_NOT_NULL( pRegistered );
    const sw::ReflectCallResult result = sw::ReflectionInvoke::callByName( *pRegistered, &subject, sw::hashed_string( "addScore" ), { sw::ReflectedValue::make<int32>( 50 ) } );
    SW_EXPECT_TRUE( result == sw::ReflectCallResult::Ok );
    SW_EXPECT_EQUAL( 50, subject._score );
}

namespace
{
    struct MethodTableTestSubject
    {
        int32  _score{ 0 };
        int32& _ref; // 참조 멤버 — 기본 생성할 수 없다

        static sw::TaskValue invokeAddScore( void* pObject, const sw::TaskArgs& args )
        {
            MethodTableTestSubject& subject = *static_cast<MethodTableTestSubject*>( pObject );
            subject._score += args.get<int32>( 0 );
            return sw::TaskValue{ subject._score };
        }
    };

    /** @brief 회차마다 다른 이름의 시험 타입 · 열거형을 만든다 — `--test-repeat` 로 같은 프로세스에서 다시 돌아도 처음처럼(Shipping 은 해제가 없다). */
    struct TwinNameFactory
    {
        sw::string _suffix;

        sw::TypeInfo makeType( const utf8* pNamespace ) const
        {
            sw::TypeInfo                                    info;
            sw::fixed_string<sw::constant::buffer::kMax128> name;
            formatstring( name, "TwinType%#", _suffix );
            info._name = sw::hashed_string( name.c_str() );
            formatstring( name, "%#::TwinType%#", pNamespace, _suffix );
            info._fullyQualifiedName = sw::hashed_string( name.c_str() );
            info._moduleName         = sw::hashed_string( "TestShortNameCollision" );
            return info;
        }

        sw::EnumInfo makeEnum( const utf8* pNamespace ) const
        {
            sw::EnumInfo                                    info;
            sw::fixed_string<sw::constant::buffer::kMax128> name;
            formatstring( name, "TwinEnum%#", _suffix );
            info._name = sw::hashed_string( name.c_str() );
            formatstring( name, "%#::TwinEnum%#", pNamespace, _suffix );
            info._fullyQualifiedName = sw::hashed_string( name.c_str() );
            info._moduleName         = sw::hashed_string( "TestShortNameCollision" );
            info._size               = 1;
            return info;
        }
    };

    TwinNameFactory makeTwinNameFactory()
    {
        static int32 s_runIndex = 0;
        return TwinNameFactory{ sw::to_string( ++s_runIndex ) };
    }

    // 대소문자 무시 FNV-1a 32 비트가 같은 이름 쌍이다(생일 탐색으로 찾았다). 바이너리 태그는 타입 · 필드를 이 해시로 싣는다.
    constexpr const utf8* kHashTwinA = "ui.key1022789";
    constexpr const utf8* kHashTwinB = "ui.key1239192";

    /** @brief 이름 @p pFullyQualifiedName 의 빈 클래스를 시험 모듈 @p pModuleName 으로 올립니다. */
    void registerEmptyTestClass( const utf8* pShortName, const utf8* pFullyQualifiedName, const utf8* pModuleName )
    {
        sw::TypeInfo info;
        info._name               = sw::hashed_string( pShortName );
        info._fullyQualifiedName = sw::hashed_string( pFullyQualifiedName );
        info._size               = 1;
        info._moduleName         = sw::hashed_string( pModuleName );
        sw::TypeRegistryTestAccess::registerClass( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>(), info );
    }

    /** @brief 재등록 테스트의 타입 — 프로퍼티 @p propertyCount 개, 첫 프로퍼티는 세이브 대상(판정 비트가 켜진다). */
    sw::TypeInfo makeReloadProbeType( const uint32 propertyCount )
    {
        sw::TypeInfo info;
        info._name                          = sw::hashed_string( "ReregisterProbe" );
        info._fullyQualifiedName            = sw::hashed_string( "swtest::ReregisterProbe" );
        info._moduleName                    = sw::hashed_string( "TestReregister" );
        info._size                          = 16;
        static const utf8* const kArrName[] = { "_a", "_b", "_c" };
        for ( uint32 index = 0; index < propertyCount; ++index )
        {
            info._listProperty.push_back( sw::PropertyInfo{ sw::hashed_string( kArrName[index] ), sw::hashed_string( "int32" ), static_cast<size_t>( index ) * 4u } );
        }
        info._listProperty[0]._metadata.edit()._flags |= sw::PropertyMetadataFlag::SaveGame;
        return info;
    }

    struct alignas( 32 ) Aligned32Sample
    {
        float32 _arrValue[8];
    };
} // namespace

/**
 * @brief [ReflectionTypeInfoTest] 메서드 서술자 표(`FunctionDesc`)로 지은 목록 — 인자 · 반환 · 메타데이터가 들고, 생성 함수가 없는 파서 생성자 줄은 빠진다
 */
SW_TEST_CASE( ReflectionTypeInfoTest, MethodTableBuildsMethodList )
{
    static_assert( sw::ReflectDefaultCtorOf<MethodTableTestSubject>::kConstruct == nullptr );
    static_assert( sw::ReflectDefaultCtorOf<int32>::kConstruct != nullptr );

    static constexpr sw::FunctionParameterDesc kArrParam[] = {
        { "delta", "int32", "1", &sw::ReflectTypeOpsOf<int32>::kOps, nullptr, "1" },
    };
    static constexpr sw::FunctionDesc kArrMethod[] = {
        { "addScore", "addScore", "int32", &sw::ReflectTypeOpsOf<int32>::kOps, kArrParam, 1u, &MethodTableTestSubject::invokeAddScore, nullptr, { sw::FunctionMetadataFlag::Const } },
        sw::FunctionDesc::defaultConstructor<MethodTableTestSubject>( "$ctor", "void" ),
    };

    const sw::TypeInfo info{ sw::TypeDesc::makePrimitive( "MethodTableTest", "MethodTableTestModule", 16 ).withMethods( kArrMethod ) };
    SW_REQUIRE_EQUAL( size_t{ 1 }, info._listMethod.size() );
    const sw::FunctionInfo& method = info._listMethod[0];
    SW_EXPECT_TRUE( method._hashName == sw::hashed_string( "addScore" ) );
    SW_REQUIRE_EQUAL( 1u, method.getParameterCount() );
    SW_EXPECT_EQUAL( sw::string( "delta" ), method._listParameter[0]._name );
    SW_EXPECT_TRUE( method._listParameter[0].hasDefaultValue() );
    SW_EXPECT_EQUAL( sw::string( "1" ), method._listParameter[0]._defaultArgument );
    SW_EXPECT_TRUE( method._pReturnType != nullptr );
    SW_EXPECT_TRUE( method._metadata->hasFlag( sw::FunctionMetadataFlag::Const ) );

    int32                  dummy = 0;
    MethodTableTestSubject subject{ 5, dummy };
    sw::TaskArgs           args;
    args.add( int32{ 7 } );
    const sw::TaskValue result = method._invoker( &subject, args );
    (void)result;
    SW_EXPECT_EQUAL( 12, subject._score );
}

/**
 * @brief [ReflectionTypeInfoTest] 이름 · 기본 인자를 적지 않은 인자 서술자 줄은 빈 이름 · 기본 인자 없음이다(nullptr 을 글로 옮기지 않는다)
 */
SW_TEST_CASE( ReflectionTypeInfoTest, ParameterDescWithoutNameOrDefaultIsEmpty )
{
    sw::FunctionParameterDesc desc{};
    desc._pTypeName = "int32";
    const sw::FunctionParameterInfo parameter{ desc };
    SW_EXPECT_TRUE( parameter._name.empty() );
    SW_EXPECT_FALSE( parameter.hasDefaultValue() );
    SW_EXPECT_TRUE( parameter._defaultArgument.empty() );
}

/**
 * @brief [ReflectionTypeInfoTest] REFLECT 생성자 placement new
 */
SW_TEST_CASE( ReflectionTypeInfoTest, ReflectCtorPlacementNew )
{
    const sw::TypeInfo* pTypeInfo =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::CtorDemoSubject" ) );
    SW_REQUIRE_TRUE( pTypeInfo != nullptr );
    SW_EXPECT_TRUE( pTypeInfo->canConstruct() );

    const sw::FunctionInfo* pDefaultCtor = pTypeInfo->findMethod( sw::hashed_string( "$ctor" ), sw::TypeInfo::Scope::Own );
    const sw::FunctionInfo* pValueCtor   = pTypeInfo->findMethod( sw::hashed_string( "$ctor(int32)" ), sw::TypeInfo::Scope::Own );
    SW_REQUIRE_TRUE( pDefaultCtor != nullptr );
    SW_REQUIRE_TRUE( pValueCtor != nullptr );
    SW_EXPECT_TRUE( pDefaultCtor->_metadata->hasFlag( sw::FunctionMetadataFlag::Constructor ) );
    SW_EXPECT_TRUE( pValueCtor->_metadata->hasFlag( sw::FunctionMetadataFlag::Constructor ) );

    alignas( sw::CtorDemoSubject ) uint8 defaultStorage[sizeof( sw::CtorDemoSubject )]{};
    sw::CtorDemoSubject*                 pDefaultInstance = reinterpret_cast<sw::CtorDemoSubject*>( defaultStorage );
    pDefaultCtor->_invoker( pDefaultInstance, sw::TaskArgs{} );
    SW_EXPECT_EQUAL( 0, pDefaultInstance->_value );
    pDefaultInstance->~CtorDemoSubject();

    alignas( sw::CtorDemoSubject ) uint8 valueStorage[sizeof( sw::CtorDemoSubject )]{};
    sw::CtorDemoSubject*                 pValueInstance = reinterpret_cast<sw::CtorDemoSubject*>( valueStorage );
    sw::TaskArgs                         valueArgs;
    valueArgs.add( int32{ 77 } );
    pValueCtor->_invoker( pValueInstance, valueArgs );
    SW_EXPECT_EQUAL( 77, pValueInstance->_value );
    pValueInstance->~CtorDemoSubject();
}

/**
 * @brief [ReflectionTypeInfoTest] PROPERTY 어노테이션 메타 코드젠
 */
SW_TEST_CASE( ReflectionTypeInfoTest, PropertyAnnotationMetadataCodegen )
{
    const sw::TypeInfo* pTypeInfo =
        sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findType( sw::hashed_string( "sw::MetadataDemoSubject" ) );
    SW_REQUIRE_TRUE( pTypeInfo != nullptr );
    const sw::PropertyInfo* pHp = pTypeInfo->findProperty( sw::hashed_string( "_hp" ) );
    SW_REQUIRE_TRUE( pHp != nullptr );
    SW_EXPECT_EQUAL( sw::string( "Stats" ), pHp->_metadata->getEditor()._category );
    SW_EXPECT_EQUAL( sw::string( "Hit Points" ), pHp->_metadata->getEditor()._displayName );
    SW_EXPECT_EQUAL( sw::string( "Current HP" ), pHp->_metadata->getEditor()._tooltip );
    SW_EXPECT_TRUE( pHp->_metadata->hasFlag( sw::PropertyMetadataFlag::ReadOnly ) );
}

/**
 * @brief [ReflectionMetadataTest] TypeMetadata (Category, DisplayName, Tooltip, HideInMenu, CustomMeta) 검증
 */
SW_TEST_CASE( ReflectionMetadataTest, TypeMetadataQuery )
{
    const sw::TypeInfo* pType = sw::TypeRegistryTestAccess::findType<sw::MetaTestSubject>( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() );
    SW_REQUIRE_NOT_NULL( pType );

    SW_EXPECT_TRUE( pType->getCategory() == "Gameplay" );
    SW_EXPECT_TRUE( sw::string( pType->getDisplayName() ) == "Meta Test Actor" );
    SW_EXPECT_TRUE( pType->getTooltip() == "Actor for testing rich metadata" );
    SW_EXPECT_TRUE( pType->isHiddenInMenu() );

    const sw::string* pCustomValue = pType->findCustomMeta( sw::hashed_string( "CustomTag" ) );
    SW_REQUIRE_NOT_NULL( pCustomValue );
    SW_EXPECT_TRUE( *pCustomValue == "SubjectVal" );

    const sw::string* pPriority = pType->findCustomMeta( sw::hashed_string( "Priority" ) );
    SW_REQUIRE_NOT_NULL( pPriority );
    SW_EXPECT_TRUE( *pPriority == "10" );
}

/**
 * @brief [ReflectionMetadataTest] PropertyMetadata (DisplayName, Category, Tooltip, NoSave, Inspector, CustomMeta) 검증
 */
SW_TEST_CASE( ReflectionMetadataTest, PropertyMetadataQuery )
{
    const sw::TypeInfo* pType = sw::TypeRegistryTestAccess::findType<sw::MetaTestSubject>( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() );
    SW_REQUIRE_NOT_NULL( pType );

    const sw::PropertyInfo* pHealth = pType->findProperty( sw::hashed_string( "_health" ) );
    SW_REQUIRE_NOT_NULL( pHealth );

    SW_EXPECT_TRUE( pHealth->_metadata->hasFlag( sw::PropertyMetadataFlag::NoSave ) );
    SW_EXPECT_TRUE( pHealth->_metadata->getEditor()._inspector == sw::PropertyEditorMetadata::InspectorMode::Hidden );
    SW_EXPECT_TRUE( pHealth->_metadata->getEditor()._displayName == "Health Points" );
    SW_EXPECT_TRUE( pHealth->_metadata->getEditor()._category == "Stats" );
    SW_EXPECT_TRUE( pHealth->_metadata->getEditor()._tooltip == "Current health" );

    const sw::string* pUnits = pHealth->findCustomMeta( sw::hashed_string( "Units" ) );
    SW_REQUIRE_NOT_NULL( pUnits );
    SW_EXPECT_TRUE( *pUnits == "HP" );

    const sw::string* pClamp = pHealth->findCustomMeta( sw::hashed_string( "Clamp" ) );
    SW_REQUIRE_NOT_NULL( pClamp );
    SW_EXPECT_TRUE( *pClamp == "True" );

    const sw::PropertyInfo* pArmor = pType->findProperty( sw::hashed_string( "_armor" ) );
    SW_REQUIRE_NOT_NULL( pArmor );
    SW_EXPECT_TRUE( pArmor->_metadata->hasFlag( sw::PropertyMetadataFlag::NoSave ) == false );
    SW_EXPECT_TRUE( pArmor->_metadata->getEditor()._inspector == sw::PropertyEditorMetadata::InspectorMode::Default );
}

/**
 * @brief [ReflectionMetadataTest] FunctionMetadata (DisplayName, Category, Tooltip, CallInEditor, DevCommand, EditorPreview, CustomMeta) 검증
 */
SW_TEST_CASE( ReflectionMetadataTest, FunctionMetadataQuery )
{
    const sw::TypeInfo* pType = sw::TypeRegistryTestAccess::findType<sw::MetaTestSubject>( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() );
    SW_REQUIRE_NOT_NULL( pType );

    const sw::FunctionInfo* pMethod = pType->findMethod( sw::hashed_string( "resetHealth" ), sw::TypeInfo::Scope::Own );
    SW_REQUIRE_NOT_NULL( pMethod );

    SW_EXPECT_TRUE( pMethod->_metadata->getEditor()._bCallInEditor );
    SW_EXPECT_TRUE( pMethod->_metadata->getEditor()._devCommand.has_value() );
    SW_EXPECT_TRUE( pMethod->_metadata->getEditor()._displayName == "Reset Health" );
    SW_EXPECT_TRUE( pMethod->_metadata->getEditor()._category == "Actions" );
    SW_EXPECT_TRUE( pMethod->_metadata->getEditor()._tooltip == "Resets health to 100" );
    SW_EXPECT_TRUE( pMethod->_metadata->getEditor()._editorPreview == "HealthReset" );

    const sw::string* pActionType = sw::FunctionInfoTestAccess::findCustomMeta( *pMethod, sw::hashed_string( "ActionType" ) );
    SW_REQUIRE_NOT_NULL( pActionType );
    SW_EXPECT_TRUE( *pActionType == "Reset" );
}

/**
 * @brief [ReflectionMetadataTest] EnumInfo CustomMeta 검증
 */
SW_TEST_CASE( ReflectionMetadataTest, EnumMetadataQuery )
{
    const sw::EnumInfo* pEnumInfo = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findEnum( sw::hashed_string( "TestMetaEnum" ) );
    SW_REQUIRE_NOT_NULL( pEnumInfo );

    const sw::string* pDoc = EnumInfoTestAccess::findCustomMeta( *pEnumInfo, sw::hashed_string( "Doc" ) );
    SW_REQUIRE_NOT_NULL( pDoc );
    SW_EXPECT_TRUE( *pDoc == "EnumForTesting" );

    const sw::string* pVersion = EnumInfoTestAccess::findCustomMeta( *pEnumInfo, sw::hashed_string( "Version" ) );
    SW_REQUIRE_NOT_NULL( pVersion );
    SW_EXPECT_TRUE( *pVersion == "2" );
}

/**
 * @brief [ReflectionMetadataTest] 열거자 뒤의 `ENUMERATOR( … )` 가 열거자마다의 표시 메타(DisplayName · Tooltip · Hidden · Meta · Color · Unit)가 된다
 */
SW_TEST_CASE( ReflectionMetadataTest, EnumeratorMetadataQuery )
{
    const sw::EnumInfo* pEnumInfo = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findEnum( sw::hashed_string( "TestMetaEnum" ) );
    SW_REQUIRE_NOT_NULL( pEnumInfo );

    const sw::EnumeratorEditorMetadata& first = pEnumInfo->findEnumeratorEditorMetadata( sw::hashed_string( "First" ) );
    SW_EXPECT_TRUE( first._displayName == "First Choice" );
    SW_EXPECT_TRUE( first._tooltip == "The first one" );
    SW_EXPECT_FALSE( first._bHidden );
    const sw::string* pIcon = first._customMeta.find( sw::hashed_string( "Icon" ) );
    SW_REQUIRE_NOT_NULL( pIcon );
    SW_EXPECT_TRUE( *pIcon == "One" );
    // 값으로 찾는 길(`EnumNameCache::getEnumeratorEditorMetadata`)이 이름으로 찾는 것과 같은 칸을 준다. 음성 대조: 생성기가 두 키를 줄로 내지 않으면 빈 칸이라 진다.
    const sw::EnumeratorEditorMetadata& byValue = sw::EnumNameCache::getEnumeratorEditorMetadata( sw::TestMetaEnum::First );
    SW_EXPECT_TRUE( &byValue == &first );
    SW_EXPECT_TRUE( first._color == sw::hashed_string( "Signal.Error" ) );
    SW_EXPECT_TRUE( first._unit == "B/s" );

    SW_EXPECT_TRUE( pEnumInfo->findEnumeratorEditorMetadata( sw::hashed_string( "Legacy" ) )._bHidden );
    const sw::EnumeratorEditorMetadata& second = pEnumInfo->findEnumeratorEditorMetadata( sw::hashed_string( "Second" ) );
    SW_EXPECT_TRUE( second._displayName.empty() ); // 적지 않은 열거자는 기본값
    SW_EXPECT_TRUE( &second == &sw::EnumeratorEditorMetadata::getDefault() );
}

/**
 * @brief [ReflectionMetadataTest] NoSave 프로퍼티의 JSON 및 Binary 직렬화 제외 검증
 */
SW_TEST_CASE( ReflectionMetadataTest, TransientPropertySerialization )
{
    const sw::TypeInfo* pType = sw::TypeRegistryTestAccess::findType<sw::MetaTestSubject>( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() );
    SW_REQUIRE_NOT_NULL( pType );

    sw::MetaTestSubject sourceSubject;
    sourceSubject._health = 999;
    sourceSubject._armor  = 77;

    // 1) JSON 직렬화 검증: _health는 제외되고 _armor만 직렬화되어야 함
    const sw::string json = sw::JSONSerializer::serialize( &sourceSubject, *pType ).value();
    SW_EXPECT_TRUE( json.find( "_armor" ) != sw::string::npos );
    SW_EXPECT_TRUE( json.find( "_health" ) == sw::string::npos );
    SW_EXPECT_TRUE( json.find( "Health Points" ) == sw::string::npos );

    // 2) JSON 역직렬화 검증: targetSubject의 _health는 기본값을 유지해야 함
    sw::MetaTestSubject targetSubject;
    targetSubject._health = 50;
    targetSubject._armor  = 0;
    SW_EXPECT_TRUE( sw::JSONSerializer::deserialize( &targetSubject, *pType, json ).isRead() );
    SW_EXPECT_EQUAL( 77, targetSubject._armor );
    SW_EXPECT_EQUAL( 50, targetSubject._health );

    // 3) Binary 직렬화/역직렬화 검증
    sw::vector<uint8> listBin;
    SW_EXPECT_TRUE( sw::BinarySerializer::serialize( &sourceSubject, *pType, listBin ) );
    sw::MetaTestSubject binTarget;
    binTarget._health = 30;
    binTarget._armor  = 0;
    SW_EXPECT_TRUE( sw::BinarySerializer::deserialize( &binTarget, *pType, listBin.data(), listBin.size() ).isRead() );
    SW_EXPECT_EQUAL( 77, binTarget._armor );
    SW_EXPECT_EQUAL( 30, binTarget._health );
}

/**
 * @brief [ReflectionTypeRegistryTest] 배치 등록 뒤 조회 캐시가 전부 만들어져 있는지 검증
 * @details `TypeInfo` 의 이름→프로퍼티 맵과 상속 병합 목록은 첫 조회 때 `mutable` 로, 잠금 없이
 *          채워진다. 워커 둘이 같은 타입을 처음 조회하면 같은 맵에 동시에 삽입한다.
 *          등록 · 별칭 · 해제가 바뀐 타입의 캐시를 쓰기 잠금 안에서 만들어 그 창을 없앤다(`TypeRegistry::InheritanceCacheBuilder::rebuild`).
 *
 *          등록하는 자리에서 하나씩 만들 수 없다는 것이 이 테스트의 핵심이다. 타입 표는 밀집
 *          배열이라 커질 때 원소를 옮기고, 그때 `TypeInfo` 이동 생성자가 캐시를 비운다 — 뒤이은
 *          등록 하나가 앞서 만든 것을 전부 날린다. 그래서 "배치 뒤에 한 번" 이 유일하게 성립한다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, LookupCachesAreBuiltAfterRegistrationBatch )
{
    const sw::TypeRegistry& registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();

    uint32 checkedCount = 0;
    uint32 coldCount    = 0;
    registry.forEachType( [&checkedCount, &coldCount]( const sw::TypeInfo& typeInfo )
    {
        ++checkedCount;
        if ( sw::TypeInfoTestAccess::isLookupCacheBuilt( typeInfo ) == false )
            ++coldCount;
    } );

    SW_EXPECT_TRUE( checkedCount > 0 );
    SW_EXPECT_EQUAL( 0u, coldCount );
}

/**
 * @brief [ReflectionTypeRegistryTest] 부모 체인이 순환해도 멈추는지 검증
 * @details `_parentFullyQualifiedName` 은 코드젠이 적는 값이지만 `registerClass` 는 **공개 API 이고 그 값을
 *          검사하지 않는다.** 모듈이 따로따로 등록되는 핫리로드에서는 A→B→A 가 만들어질 수
 *          있으므로, 부모 체인을 거는 곳은 모두 그것을 대비해야 한다:
 *          `isDerivedFrom`(루프, 행), `findProperty`(재귀, 스택 오버플로),
 *          `getProperties`(재귀 — 스택 오버플로).
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, ParentChainLoopDoesNotHang )
{
    const sw::test::ScopedTestModule scopedModule( "TestParentLoop" );
    SW_EXPECT_LOG( "Reflection.ParentChainLoop" ); // 순환을 알리는 오류가 이 케이스가 보려는 동작이다

    sw::TypeRegistry& registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();

    sw::TypeInfo typeA;
    typeA._name                     = sw::hashed_string( "LoopA" );
    typeA._fullyQualifiedName       = sw::hashed_string( "swtest::LoopA" );
    typeA._parentFullyQualifiedName = sw::hashed_string( "swtest::LoopB" );
    typeA._moduleName               = sw::hashed_string( "TestParentLoop" );

    sw::TypeInfo typeB;
    typeB._name                     = sw::hashed_string( "LoopB" );
    typeB._fullyQualifiedName       = sw::hashed_string( "swtest::LoopB" );
    typeB._parentFullyQualifiedName = sw::hashed_string( "swtest::LoopA" );
    typeB._moduleName               = sw::hashed_string( "TestParentLoop" );

    sw::TypeRegistryTestAccess::registerClass( registry, typeA );
    sw::TypeRegistryTestAccess::registerClass( registry, typeB );

    const sw::TypeInfo* pLoopA = registry.findType( sw::hashed_string( "swtest::LoopA" ) );
    SW_REQUIRE_NOT_NULL( pLoopA );

    // 순환을 막지 않으면 이 줄에서 영원히 돈다 — 없는 이름을 물으면 체인이 끝나지 않는다.
    SW_EXPECT_FALSE( pLoopA->isDerivedFrom( sw::hashed_string( "swtest::NotThere" ) ) );
    // 재귀였던 둘은 스택을 넘긴다.
    SW_EXPECT_TRUE( pLoopA->findProperty( sw::hashed_string( "nope" ) ) == nullptr );
    SW_EXPECT_TRUE( pLoopA->getProperties().empty() );

    // 순환이어도 실제로 답이 있는 질문에는 맞게 답해야 한다.
    SW_EXPECT_TRUE( pLoopA->isDerivedFrom( sw::hashed_string( "swtest::LoopB" ) ) );

    // 포인터 걷기도 같은 순환에서 멈추고, 있는 답은 낸다.
    const sw::TypeInfo* pLoopB = registry.findType( sw::hashed_string( "swtest::LoopB" ) );
    SW_REQUIRE_NOT_NULL( pLoopB );
    SW_EXPECT_TRUE( pLoopA->isDerivedFrom( pLoopB ) );
    SW_EXPECT_TRUE( pLoopB->isDerivedFrom( pLoopA ) );
    // 순환은 조상 표를 세울 수 없다 — 그래도 위 답은 걷기가 냈다.
    SW_EXPECT_FALSE( sw::TypeInfoTestAccess::hasAncestorDisplay( *pLoopA ) );
    sw::TypeInfo typeStranger;
    typeStranger._fullyQualifiedName = sw::hashed_string( "swtest::LoopStranger" );
    SW_EXPECT_FALSE( pLoopA->isDerivedFrom( &typeStranger ) );

    registry.unregisterTypesByModule( "TestParentLoop" );
}

/**
 * @brief [ReflectionTypeRegistryTest] 부모 포인터가 등록에서 풀리고, 포인터 걷기가 이름 걷기와 같은 답을 내는지
 * @details 등록 배치 끝(`TypeRegistry::InheritanceCacheBuilder::rebuild`)에서 부모를 포인터로 한 번 풀어 두고, 캐스트는 그 포인터만 걷는다 —
 *          조상마다 `findType(_parentFullyQualifiedName)`(잠금 + 해시맵)을 부르지 않는다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, ParentTypePointerIsResolvedAfterBatch )
{
    const sw::test::ScopedTestModule scopedModule( "TestParentChain" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();

    sw::TypeInfo typeRoot;
    typeRoot._name               = sw::hashed_string( "ChainRoot" );
    typeRoot._fullyQualifiedName = sw::hashed_string( "swtest::ChainRoot" );
    typeRoot._moduleName         = sw::hashed_string( "TestParentChain" );

    sw::TypeInfo typeMid;
    typeMid._name                     = sw::hashed_string( "ChainMid" );
    typeMid._fullyQualifiedName       = sw::hashed_string( "swtest::ChainMid" );
    typeMid._parentFullyQualifiedName = sw::hashed_string( "swtest::ChainRoot" );
    typeMid._moduleName               = sw::hashed_string( "TestParentChain" );

    sw::TypeInfo typeLeaf;
    typeLeaf._name                     = sw::hashed_string( "ChainLeaf" );
    typeLeaf._fullyQualifiedName       = sw::hashed_string( "swtest::ChainLeaf" );
    typeLeaf._parentFullyQualifiedName = sw::hashed_string( "swtest::ChainMid" );
    typeLeaf._moduleName               = sw::hashed_string( "TestParentChain" );

    sw::TypeRegistryTestAccess::registerClass( registry, typeRoot );
    sw::TypeRegistryTestAccess::registerClass( registry, typeMid );
    sw::TypeRegistryTestAccess::registerClass( registry, typeLeaf );

    const sw::TypeInfo* pRoot = registry.findType( sw::hashed_string( "swtest::ChainRoot" ) );
    const sw::TypeInfo* pMid  = registry.findType( sw::hashed_string( "swtest::ChainMid" ) );
    const sw::TypeInfo* pLeaf = registry.findType( sw::hashed_string( "swtest::ChainLeaf" ) );
    SW_REQUIRE_NOT_NULL( pRoot );
    SW_REQUIRE_NOT_NULL( pMid );
    SW_REQUIRE_NOT_NULL( pLeaf );

    // 배치 끝에서 풀린 포인터는 레지스트리의 그 항목 자체다.
    const sw::TypeInfo::Chain leafChain = pLeaf->getTypeChain();
    SW_REQUIRE_EQUAL( 3u, leafChain.size() );
    SW_EXPECT_TRUE( leafChain[1] == pMid );
    SW_EXPECT_TRUE( leafChain[2] == pRoot );
    SW_EXPECT_EQUAL( 1u, pRoot->getTypeChain().size() );

    // 포인터 걷기 — 자기 자신·조상은 true, 자손·무관·nullptr 은 false.
    SW_EXPECT_TRUE( pLeaf->isDerivedFrom( pLeaf ) );
    SW_EXPECT_TRUE( pLeaf->isDerivedFrom( pMid ) );
    SW_EXPECT_TRUE( pLeaf->isDerivedFrom( pRoot ) );
    SW_EXPECT_FALSE( pRoot->isDerivedFrom( pLeaf ) );
    SW_EXPECT_FALSE( pMid->isDerivedFrom( pLeaf ) );
    SW_EXPECT_FALSE( pLeaf->isDerivedFrom( static_cast<const sw::TypeInfo*>( nullptr ) ) );

    // 이름 걷기도 같은 답 — 정규 이름과 짧은 이름 둘 다.
    SW_EXPECT_TRUE( pLeaf->isDerivedFrom( sw::hashed_string( "swtest::ChainRoot" ) ) );
    SW_EXPECT_TRUE( pLeaf->isDerivedFrom( sw::hashed_string( "ChainRoot" ) ) );
    SW_EXPECT_FALSE( pRoot->isDerivedFrom( sw::hashed_string( "swtest::ChainLeaf" ) ) );

    registry.unregisterTypesByModule( "TestParentChain" );
}

/**
 * @brief [ReflectionTypeRegistryTest] 조상 표 — 배치 끝에 세워지고, 걷기와 같은 답을 내며, 사슬이 바뀌면 따라온다
 * @details 캐스트의 핫패스는 `isDerivedFrom( const TypeInfo* )` 다. 등록 배치 끝에 타입마다 루트부터의 `_typeID` 표를
 *          적어 두고, 검사는 로드 둘과 비교 하나다(HotSpot 의 primary supers display). 지켜야 할 것 넷:
 *          (1) 표의 답은 걷기의 답과 같다 (2) 표가 없는 쪽(레지스트리 밖 사본 · 표보다 깊은 사슬)은 걷기로
 *          폴백해 같은 답을 낸다 (3) 재등록으로 부모가 바뀌면 옛 표로 답하지 않는다 (4) 모듈 해제 뒤 남은
 *          타입은 표를 다시 세워 답한다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, AncestorDisplayMatchesTraversalAndFollowsRechain )
{
    const sw::test::ScopedTestModule scopedModule( "TestAncestorDisplay" );

    sw::TypeRegistry&       registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::hashed_string moduleName( "TestAncestorDisplay" );

    auto makeType = [&]( const utf8* pName, const utf8* pFullyQualifiedName, const utf8* pParentFullyQualifiedName )
    {
        sw::TypeInfo type;
        type._name               = sw::hashed_string( pName );
        type._fullyQualifiedName = sw::hashed_string( pFullyQualifiedName );
        if ( pParentFullyQualifiedName != nullptr )
            type._parentFullyQualifiedName = sw::hashed_string( pParentFullyQualifiedName );
        type._moduleName = moduleName;
        return type;
    };

    sw::TypeRegistryTestAccess::registerClass( registry, makeType( "DispRoot", "swtest::DispRoot", nullptr ) );
    sw::TypeRegistryTestAccess::registerClass( registry, makeType( "DispMid", "swtest::DispMid", "swtest::DispRoot" ) );
    sw::TypeRegistryTestAccess::registerClass( registry, makeType( "DispLeaf", "swtest::DispLeaf", "swtest::DispMid" ) );
    sw::TypeRegistryTestAccess::registerClass( registry, makeType( "DispOther", "swtest::DispOther", nullptr ) );
    // 표보다 깊은 사슬 — Deep0 … Deep9 (깊이 9).
    const utf8* arrDeepFullyQualifiedName[10] = { "swtest::Deep0", "swtest::Deep1", "swtest::Deep2", "swtest::Deep3", "swtest::Deep4",
                                                  "swtest::Deep5", "swtest::Deep6", "swtest::Deep7", "swtest::Deep8", "swtest::Deep9" };
    for ( uint32 index = 0; index < 10; ++index )
    {
        sw::TypeRegistryTestAccess::registerClass( registry, makeType( arrDeepFullyQualifiedName[index] + 8, arrDeepFullyQualifiedName[index], index == 0 ? nullptr : arrDeepFullyQualifiedName[index - 1] ) );
    }

    auto find = [&]( const utf8* pFullyQualifiedName )
    {
        const sw::TypeInfo* pType = registry.findType( sw::hashed_string( pFullyQualifiedName ) );
        return pType;
    };
    const sw::TypeInfo* pRoot  = find( "swtest::DispRoot" );
    const sw::TypeInfo* pMid   = find( "swtest::DispMid" );
    const sw::TypeInfo* pLeaf  = find( "swtest::DispLeaf" );
    const sw::TypeInfo* pOther = find( "swtest::DispOther" );
    SW_REQUIRE_NOT_NULL( pRoot );
    SW_REQUIRE_NOT_NULL( pMid );
    SW_REQUIRE_NOT_NULL( pLeaf );
    SW_REQUIRE_NOT_NULL( pOther );

    // 배치 끝에 표가 서 있다.
    SW_EXPECT_TRUE( sw::TypeInfoTestAccess::hasAncestorDisplay( *pRoot ) );
    SW_EXPECT_TRUE( sw::TypeInfoTestAccess::hasAncestorDisplay( *pMid ) );
    SW_EXPECT_TRUE( sw::TypeInfoTestAccess::hasAncestorDisplay( *pLeaf ) );

    // (1) 표의 답 — 자기·조상은 true, 자손·형제·무관·nullptr 은 false.
    SW_EXPECT_TRUE( pLeaf->isDerivedFrom( pLeaf ) );
    SW_EXPECT_TRUE( pLeaf->isDerivedFrom( pMid ) );
    SW_EXPECT_TRUE( pLeaf->isDerivedFrom( pRoot ) );
    SW_EXPECT_FALSE( pRoot->isDerivedFrom( pLeaf ) );
    SW_EXPECT_FALSE( pMid->isDerivedFrom( pLeaf ) );
    SW_EXPECT_FALSE( pLeaf->isDerivedFrom( pOther ) );
    SW_EXPECT_FALSE( pOther->isDerivedFrom( pRoot ) );
    SW_EXPECT_FALSE( pLeaf->isDerivedFrom( static_cast<const sw::TypeInfo*>( nullptr ) ) );

    // (2a) 레지스트리 밖 사본 — 손으로 만든 같은 이름의 TypeInfo(테스트 목의 `StaticType()` 이 이렇다. 자기 `_typeID`
    //      를 따로 가진다)는 이름으로 같은 타입이다. 표가 이름을 적는 이유. 표 쪽에서도, 걷기 쪽에서도 같은 답.
    sw::TypeInfo midCopy;
    midCopy._name                     = sw::hashed_string( "DispMid" );
    midCopy._fullyQualifiedName       = sw::hashed_string( "swtest::DispMid" );
    midCopy._parentFullyQualifiedName = sw::hashed_string( "swtest::DispRoot" );
    midCopy._typeID                   = 0xC0FFEE;
    SW_EXPECT_TRUE( pLeaf->isDerivedFrom( &midCopy ) );
    SW_EXPECT_TRUE( midCopy.isDerivedFrom( pRoot ) );
    SW_EXPECT_FALSE( midCopy.isDerivedFrom( pLeaf ) );
    SW_EXPECT_FALSE( midCopy.isDerivedFrom( pOther ) );
    SW_EXPECT_TRUE( sw::TypeInfoTestAccess::hasAncestorDisplay( midCopy ) );
    // 이름이 없는 TypeInfo 는 표를 세울 수 없다 — 아무와도 같지 않다.
    sw::TypeInfo nameless;
    SW_EXPECT_FALSE( nameless.isDerivedFrom( pRoot ) );
    SW_EXPECT_FALSE( pLeaf->isDerivedFrom( &nameless ) );
    SW_EXPECT_FALSE( sw::TypeInfoTestAccess::hasAncestorDisplay( nameless ) );
    // 레지스트리 항목의 복사본은 표가 비어 나온다 — 첫 조회가 다시 세운다.
    sw::TypeInfo leafCopy = *pLeaf;
    SW_EXPECT_FALSE( sw::TypeInfoTestAccess::hasAncestorDisplay( leafCopy ) );
    SW_EXPECT_TRUE( leafCopy.isDerivedFrom( pRoot ) );
    SW_EXPECT_TRUE( sw::TypeInfoTestAccess::hasAncestorDisplay( leafCopy ) );
    SW_EXPECT_FALSE( leafCopy.isDerivedFrom( pOther ) );

    // (2b) 표보다 깊은 사슬 — Deep7 까지는 표, Deep8 부터는 걷기. 답은 같다.
    const sw::TypeInfo* pDeep0 = find( "swtest::Deep0" );
    const sw::TypeInfo* pDeep7 = find( "swtest::Deep7" );
    const sw::TypeInfo* pDeep8 = find( "swtest::Deep8" );
    const sw::TypeInfo* pDeep9 = find( "swtest::Deep9" );
    SW_REQUIRE_NOT_NULL( pDeep0 );
    SW_REQUIRE_NOT_NULL( pDeep7 );
    SW_REQUIRE_NOT_NULL( pDeep8 );
    SW_REQUIRE_NOT_NULL( pDeep9 );
    SW_EXPECT_TRUE( sw::TypeInfoTestAccess::hasAncestorDisplay( *pDeep7 ) );
    SW_EXPECT_FALSE( sw::TypeInfoTestAccess::hasAncestorDisplay( *pDeep8 ) );
    SW_EXPECT_FALSE( sw::TypeInfoTestAccess::hasAncestorDisplay( *pDeep9 ) );
    SW_EXPECT_TRUE( pDeep9->isDerivedFrom( pDeep0 ) );
    SW_EXPECT_TRUE( pDeep9->isDerivedFrom( pDeep8 ) );
    SW_EXPECT_TRUE( pDeep8->isDerivedFrom( pDeep7 ) );
    SW_EXPECT_FALSE( pDeep0->isDerivedFrom( pDeep9 ) );
    SW_EXPECT_FALSE( pDeep7->isDerivedFrom( pDeep8 ) );
    SW_EXPECT_FALSE( pDeep9->isDerivedFrom( pRoot ) );

    // (3) 재등록으로 Mid 의 부모가 Root → Other 로 바뀐다. 배치 밖 등록은 그 타입과 자손의 표를 그 자리에서 새 사슬로 다시 짓는다(W-R1) —
    //     배치 끝을 부르기 전에도 옛 표로 답하지 않는다. 등록으로 포인터가 옮겨질 수 있어 다시 찾는다.
    sw::TypeRegistryTestAccess::registerClass( registry, makeType( "DispMid", "swtest::DispMid", "swtest::DispOther" ) );
    pRoot  = find( "swtest::DispRoot" );
    pMid   = find( "swtest::DispMid" );
    pLeaf  = find( "swtest::DispLeaf" );
    pOther = find( "swtest::DispOther" );
    SW_REQUIRE_NOT_NULL( pLeaf );
    SW_EXPECT_TRUE( sw::TypeInfoTestAccess::hasAncestorDisplay( *pLeaf ) );
    SW_EXPECT_FALSE( pLeaf->isDerivedFrom( pRoot ) );
    SW_EXPECT_TRUE( pLeaf->isDerivedFrom( pOther ) );
    SW_EXPECT_TRUE( pLeaf->isDerivedFrom( pMid ) );

    // (3b) 부모가 아직 등록되지 않은 타입 — `Component` 처럼 REFLECT 가 아닌 기반이거나 아직 안 올라온 모듈.
    //      안 풀리는 부모는 사슬의 끝이라 표는 선다(걷기가 매번 그 이름을 잠금 잡고 찾던 것이 사라진다). 부모가
    //      뒤늦게 등록되면 등록이 표를 비우고, 다음 조회가 이어진 사슬로 다시 세운다.
    sw::TypeRegistryTestAccess::registerClass( registry, makeType( "DispOrphan", "swtest::DispOrphan", "swtest::DispLateParent" ) );
    const sw::TypeInfo* pOrphan = find( "swtest::DispOrphan" );
    pRoot                       = find( "swtest::DispRoot" );
    SW_REQUIRE_NOT_NULL( pOrphan );
    SW_REQUIRE_NOT_NULL( pRoot );
    SW_EXPECT_TRUE( sw::TypeInfoTestAccess::hasAncestorDisplay( *pOrphan ) );
    // 못 푸는 부모는 같은 세대 동안 다시 찾지 않는다 — 두 번 물어도 nullptr 이고, 부모가 등록되면(세대가 오르면) 풀린다.
    SW_EXPECT_EQUAL( 1u, pOrphan->getTypeChain().size() );
    SW_EXPECT_EQUAL( 1u, pOrphan->getTypeChain().size() );
    SW_EXPECT_FALSE( pOrphan->isDerivedFrom( pRoot ) );
    SW_EXPECT_TRUE( pOrphan->isDerivedFrom( pOrphan ) );
    sw::TypeRegistryTestAccess::registerClass( registry, makeType( "DispLateParent", "swtest::DispLateParent", "swtest::DispRoot" ) );
    pOrphan = find( "swtest::DispOrphan" );
    pRoot   = find( "swtest::DispRoot" );
    SW_REQUIRE_NOT_NULL( pOrphan );
    SW_EXPECT_TRUE( pOrphan->getTypeChain().size() >= 2 && pOrphan->getTypeChain()[1] == find( "swtest::DispLateParent" ) );
    SW_EXPECT_TRUE( sw::TypeInfoTestAccess::hasAncestorDisplay( *pOrphan ) ); // 부모 등록이 자손의 표를 이어진 사슬로 다시 지었다
    SW_EXPECT_TRUE( pOrphan->isDerivedFrom( pRoot ) );
    SW_EXPECT_TRUE( sw::TypeInfoTestAccess::hasAncestorDisplay( *pOrphan ) );
    SW_EXPECT_TRUE( pOrphan->isDerivedFrom( find( "swtest::DispLateParent" ) ) );

    // (4) 모듈 해제는 내려간 타입의 자손만 다시 짓는다 — 무관한 픽스처(DummySubject → DummyBase)의 표는 그대로 답한다.
    registry.unregisterTypesByModule( "TestAncestorDisplay" );
    const sw::TypeInfo* pSubject = find( "sw::DummySubject" );
    const sw::TypeInfo* pBase    = find( "sw::DummyBase" );
    SW_REQUIRE_NOT_NULL( pSubject );
    SW_REQUIRE_NOT_NULL( pBase );
    SW_EXPECT_TRUE( sw::TypeInfoTestAccess::hasAncestorDisplay( *pSubject ) );
    SW_EXPECT_TRUE( pSubject->isDerivedFrom( pBase ) );
    SW_EXPECT_TRUE( sw::TypeInfoTestAccess::hasAncestorDisplay( *pSubject ) );
    SW_EXPECT_FALSE( pBase->isDerivedFrom( pSubject ) );
    SW_EXPECT_NULL( find( "swtest::DispLeaf" ) );
}

/**
 * @brief [ReflectionTypeInfoTest] 계층 프로퍼티 조회는 병합 목록과 같은 답을 낸다 — 이름 · 별칭 · 실패
 * @details `findProperty` 는 `getProperties()` 가 지어 둔 맵 하나로 답한다. 병합 목록의 모든 항목이
 *          이름으로 그 항목 자신을 내고, 별칭도 같은 항목을 내며, 없는 이름은
 *          nullptr 여야 한다. 부모가 없는 타입은 자기 목록으로 답한다.
 */
SW_TEST_CASE( ReflectionTypeInfoTest, FindPropertyInHierarchyMatchesMergedList )
{
    const sw::TypeRegistry& registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::TypeInfo*     pSubject = registry.findType( sw::hashed_string( "sw::DummySubject" ) );
    const sw::TypeInfo*     pBase    = registry.findType( sw::hashed_string( "sw::DummyBase" ) );
    SW_REQUIRE_NOT_NULL( pSubject );
    SW_REQUIRE_NOT_NULL( pBase );

    const sw::PropertyListView listMerged = pSubject->getProperties();
    SW_EXPECT_TRUE( listMerged.size() >= pSubject->_listProperty.size() );
    uint32 checkedCount = 0;
    for ( const sw::PropertyInfo& prop : listMerged )
    {
        const sw::PropertyInfo* pFound = pSubject->findProperty( prop._name );
        SW_REQUIRE_NOT_NULL( pFound );
        SW_EXPECT_TRUE( pFound == &prop );
        for ( const sw::hashed_string& alias : prop._listAlias )
        {
            if ( alias.empty() == false )
                SW_EXPECT_TRUE( pSubject->findProperty( alias ) == &prop );
        }
        ++checkedCount;
    }
    SW_EXPECT_TRUE( checkedCount > 0 );
    SW_EXPECT_NULL( pSubject->findProperty( sw::hashed_string( "_noSuchPropertyAnywhere" ) ) );

    // 부모가 없는 기반은 자기 목록으로 답한다 — 병합 목록이 곧 자기 목록이다.
    for ( const sw::PropertyInfo& prop : pBase->getProperties() )
    {
        SW_EXPECT_TRUE( pBase->findProperty( prop._name ) == pBase->findProperty( prop._name, sw::TypeInfo::Scope::Own ) );
    }
}

/**
 * @brief [ReflectionTypeInfoTest] 병합 목록이 선형 임계(4)를 넘는 타입은 맵으로 답한다 — 이름 · 별칭 · 파생 우선 · 실패
 * @details 위 테스트의 픽스처는 병합 목록이 작아 선형 경로만 지난다. 여기서는 손으로 만든 사슬(기반 3 · 파생 3, 파생이
 *          기반 이름 하나를 다시 적는다)로 맵 경로를 지나게 한다. 파생이 다시 적은 이름은 등록이 오류를 남기고, 찾기는
 *          파생의 항목(오프셋이 다르다)으로 답한다 — 병합 규칙과 같다.
 */
SW_TEST_CASE( ReflectionTypeInfoTest, FindPropertyInHierarchyUsesMergedMapWhenLarge )
{
    const sw::test::ScopedTestModule scopedModule( "TestHierarchyMap" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();

    sw::TypeInfo typeRoot;
    typeRoot._name               = sw::hashed_string( "MapRoot" );
    typeRoot._fullyQualifiedName = sw::hashed_string( "swtest::MapRoot" );
    typeRoot._moduleName         = sw::hashed_string( "TestHierarchyMap" );
    typeRoot._listProperty.emplace_back( sw::hashed_string( "_alpha" ), sw::hashed_string( "int32" ), size_t{ 0 } );
    typeRoot._listProperty.emplace_back( sw::hashed_string( "_beta" ), sw::hashed_string( "int32" ), size_t{ 4 } );
    typeRoot._listProperty.emplace_back( sw::hashed_string( "_gamma" ), sw::hashed_string( "int32" ), size_t{ 8 } );
    typeRoot._listProperty.back()._listAlias.push_back( sw::hashed_string( "_gammaOld" ) );

    sw::TypeInfo typeLeaf;
    typeLeaf._name                     = sw::hashed_string( "MapLeaf" );
    typeLeaf._fullyQualifiedName       = sw::hashed_string( "swtest::MapLeaf" );
    typeLeaf._parentFullyQualifiedName = sw::hashed_string( "swtest::MapRoot" );
    typeLeaf._moduleName               = sw::hashed_string( "TestHierarchyMap" );
    typeLeaf._listProperty.emplace_back( sw::hashed_string( "_delta" ), sw::hashed_string( "int32" ), size_t{ 12 } );
    typeLeaf._listProperty.emplace_back( sw::hashed_string( "_beta" ), sw::hashed_string( "int32" ), size_t{ 16 } ); // 기반 이름을 다시 적는다
    typeLeaf._listProperty.emplace_back( sw::hashed_string( "_epsilon" ), sw::hashed_string( "int32" ), size_t{ 20 } );

    sw::TypeRegistryTestAccess::registerClass( registry, typeRoot );
    SW_EXPECT_LOG( "Reflection.PropertyHidesBase" );
    sw::TypeRegistryTestAccess::registerClass( registry, typeLeaf );

    const sw::TypeInfo* pLeaf = registry.findType( sw::hashed_string( "swtest::MapLeaf" ) );
    SW_REQUIRE_NOT_NULL( pLeaf );
    const sw::PropertyListView listMerged = pLeaf->getProperties();
    SW_EXPECT_EQUAL( size_t( 5 ), listMerged.size() ); // 3 + 3 - 겹친 이름 1
    SW_EXPECT_TRUE( listMerged.size() > sw::constant::reflection::kLinearSearchThreshold );

    // 이름마다 병합 목록의 그 항목 자신.
    for ( const sw::PropertyInfo& prop : listMerged )
    {
        SW_EXPECT_TRUE( pLeaf->findProperty( prop._name ) == &prop );
    }
    // 파생이 다시 적은 이름은 파생의 오프셋.
    const sw::PropertyInfo* pBeta = pLeaf->findProperty( sw::hashed_string( "_beta" ) );
    SW_REQUIRE_NOT_NULL( pBeta );
    SW_EXPECT_EQUAL( size_t( 16 ), pBeta->getOffset() );
    // 기반의 별칭도 같은 항목.
    const sw::PropertyInfo* pGamma = pLeaf->findProperty( sw::hashed_string( "_gammaOld" ) );
    SW_REQUIRE_NOT_NULL( pGamma );
    SW_EXPECT_TRUE( pGamma->_name == sw::hashed_string( "_gamma" ) );
    SW_EXPECT_EQUAL( size_t( 8 ), pGamma->getOffset() );
    SW_EXPECT_NULL( pLeaf->findProperty( sw::hashed_string( "_zeta" ) ) );

    registry.unregisterTypesByModule( "TestHierarchyMap" );
}

/**
 * @brief [ReflectionTypeInfoTest] C++ 이름이 달라도 속성 이름이 기반 칸과 같으면 등록이 오류를 남긴다(`_glide` 와 기반 `_bGlide` → `glide`)
 * @details 속성으로 읽는 문서(`XMLFields`)에서 `glide="..."` 하나가 두 칸에 걸려 기반 칸이 읽히지 않는다. 한 형식 안의 겹침은 파서 픽스처 `PropertyMemberKeyTwice.h` 가 본다.
 */
SW_TEST_CASE( ReflectionTypeInfoTest, DerivedPropertySharingBaseAttributeNameIsReported )
{
    const sw::test::ScopedTestModule scopedModule( "TestSharedDataName" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();

    sw::TypeInfo typeBase;
    typeBase._name               = sw::hashed_string( "SharedNameBase" );
    typeBase._fullyQualifiedName = sw::hashed_string( "swtest::SharedNameBase" );
    typeBase._moduleName         = sw::hashed_string( "TestSharedDataName" );
    typeBase._listProperty.emplace_back( sw::hashed_string( "_bGlide" ), sw::hashed_string( "bool" ), size_t{ 0 } );

    sw::TypeInfo typeDerived;
    typeDerived._name                     = sw::hashed_string( "SharedNameDerived" );
    typeDerived._fullyQualifiedName       = sw::hashed_string( "swtest::SharedNameDerived" );
    typeDerived._parentFullyQualifiedName = sw::hashed_string( "swtest::SharedNameBase" );
    typeDerived._moduleName               = sw::hashed_string( "TestSharedDataName" );
    typeDerived._listProperty.emplace_back( sw::hashed_string( "_glide" ), sw::hashed_string( "float32" ), size_t{ 4 } );

    sw::TypeRegistryTestAccess::registerClass( registry, typeBase );
    SW_EXPECT_LOG( "Reflection.PropertySharesDataName" );
    sw::TypeRegistryTestAccess::registerClass( registry, typeDerived );

    registry.unregisterTypesByModule( "TestSharedDataName" );
}

/**
 * @brief [ReflectionTypeRegistryTest] `TypeLookupCache` 가 레지스트리 세대를 따라 답을 갱신하는지
 * @details 코드젠의 `StaticType()` 과 `Component::getTypeInfo()` 가 이 칸을 쓴다. 세대가 같으면 지난 답,
 *          등록·해제로 세대가 오르면 다시 찾는다 — 미등록 → 등록 → 해제 세 단계에서 답이 따라와야 한다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, TypeLookupCacheFollowsRegistryGeneration )
{
    const sw::test::ScopedTestModule scopedModule( "TestLookupCache" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::hashed_string          fullyQualifiedName( "swtest::CacheProbe" );
    sw::TypeLookupCache              cache;

    const uint32 generationBefore = registry.getGeneration();
    SW_EXPECT_NULL( cache.find( fullyQualifiedName ) );
    // 같은 세대의 두 번째 조회는 캐시에서 온다(값은 같아야 한다).
    SW_EXPECT_NULL( cache.find( fullyQualifiedName ) );

    sw::TypeInfo typeProbe;
    typeProbe._name               = sw::hashed_string( "CacheProbe" );
    typeProbe._fullyQualifiedName = fullyQualifiedName;
    typeProbe._moduleName         = sw::hashed_string( "TestLookupCache" );
    sw::TypeRegistryTestAccess::registerClass( registry, typeProbe );

    SW_EXPECT_TRUE( registry.getGeneration() != generationBefore );
    const sw::TypeInfo* pProbe = cache.find( fullyQualifiedName );
    SW_REQUIRE_NOT_NULL( pProbe );
    SW_EXPECT_TRUE( pProbe == registry.findType( fullyQualifiedName ) );
    SW_EXPECT_TRUE( cache.find( fullyQualifiedName ) == pProbe );

    registry.unregisterTypesByModule( "TestLookupCache" );
    SW_EXPECT_NULL( cache.find( fullyQualifiedName ) );
    SW_EXPECT_NULL( registry.findType( fullyQualifiedName ) );
    // 같은 판 교체: 같은 정규 이름을 다시 등록하면 새 객체가 서고(묘비는 죽은 채 남는다), 세대가 올라 칸도 새 객체를 낸다.
    sw::TypeRegistryTestAccess::registerClass( registry, typeProbe );
    const sw::TypeInfo* const pRevived = registry.findType( fullyQualifiedName );
    SW_REQUIRE_NOT_NULL( pRevived );
    SW_EXPECT_TRUE( pRevived != pProbe );
    SW_EXPECT_TRUE( cache.find( fullyQualifiedName ) == pRevived );
    SW_EXPECT_TRUE( pRevived->isAlive() );
    SW_EXPECT_FALSE( pProbe->isAlive() );
    registry.unregisterTypesByModule( "TestLookupCache" );
    SW_EXPECT_NULL( cache.find( fullyQualifiedName ) );
    SW_EXPECT_FALSE( pRevived->isAlive() );
}

/**
 * @brief [ReflectionTypeRegistryTest] 같은 모듈을 다시 내려도 앞선 내리기가 남긴 묘비는 그대로이고(죽은 채 빈 목록을 답한다), 그 사이 새로 오른 타입만 내려간다(감사 Z)
 * @details 묘비를 내릴 때마다 다시 비우면 상속 목록의 발행을 거뒀다가 다시 내는 틈이 생긴다. 한 스레드에서는 그 틈이 보이지 않아 끝 상태만 본다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, SecondUnloadLeavesEarlierTombstonesAlone )
{
    const sw::test::ScopedTestModule scopedModule( "TestTombstoneUnload" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::hashed_string          firstFullyQualifiedName( "swtest::TombstoneFirst" );
    const sw::hashed_string          secondFullyQualifiedName( "swtest::TombstoneSecond" );
    const auto                       countProperties = []( const sw::TypeInfo& type )
    {
        size_t count = 0;
        for ( [[maybe_unused]] const sw::PropertyInfo& prop : type.getProperties() )
        {
            ++count;
        }
        return count;
    };

    sw::TypeInfo first;
    first._name               = sw::hashed_string( "TombstoneFirst" );
    first._fullyQualifiedName = firstFullyQualifiedName;
    first._moduleName         = sw::hashed_string( "TestTombstoneUnload" );
    sw::TypeRegistryTestAccess::registerClass( registry, first );
    const sw::TypeInfo* const pFirst = registry.findType( firstFullyQualifiedName );
    SW_REQUIRE_NOT_NULL( pFirst );
    registry.unregisterTypesByModule( "TestTombstoneUnload" );
    SW_EXPECT_FALSE( pFirst->isAlive() );

    sw::TypeInfo second;
    second._name               = sw::hashed_string( "TombstoneSecond" );
    second._fullyQualifiedName = secondFullyQualifiedName;
    second._moduleName         = sw::hashed_string( "TestTombstoneUnload" );
    sw::TypeRegistryTestAccess::registerClass( registry, second );
    const sw::TypeInfo* const pSecond = registry.findType( secondFullyQualifiedName );
    SW_REQUIRE_NOT_NULL( pSecond );
    SW_EXPECT_NULL( registry.findType( firstFullyQualifiedName ) ); // 묘비는 찾기에 나오지 않는다

    registry.unregisterTypesByModule( "TestTombstoneUnload" );
    SW_EXPECT_FALSE( pSecond->isAlive() );
    SW_EXPECT_FALSE( pFirst->isAlive() );
    SW_EXPECT_EQUAL( size_t{ 0 }, countProperties( *pFirst ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, countProperties( *pSecond ) );
    SW_EXPECT_NULL( registry.findType( firstFullyQualifiedName ) );
    SW_EXPECT_NULL( registry.findType( secondFullyQualifiedName ) );
}

/**
 * @brief [ReflectionTypeRegistryTest] 레지스트리를 파괴하면 타입 캐시의 답이 버려진다
 * @details 정적 `TypeLookupCache` 는 레지스트리보다 오래 산다. 엔진을 다시 만들면 옛 레지스트리의 `TypeInfo` 는 지워졌으므로,
 *          파괴가 세대를 올려 칸의 답이 더는 적중하지 않아야 한다. 적중하면 해제된 객체를 내준다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, TypeLookupCacheDropsAnswerWhenARegistryIsDestroyed )
{
    const sw::hashed_string fullyQualifiedName( "sw::DummySubject" );
    sw::TypeLookupCache     cache;
    const sw::TypeInfo*     pFound = cache.find( fullyQualifiedName );
    SW_REQUIRE_NOT_NULL( pFound );

    const sw::TypeInfo* pCached = nullptr;
    SW_EXPECT_TRUE( cache._slot.tryGet( sw::TypeTableGeneration::getCurrent(), pCached ) );
    SW_EXPECT_TRUE( pCached == pFound );
    SW_EXPECT_EQUAL( sw::TypeRegistry::getGeneration(), sw::TypeTableGeneration::getCurrent() );

    {
        const sw::TypeRegistry discardedRegistry;
    }
    pCached = nullptr;
    SW_EXPECT_FALSE( cache._slot.tryGet( sw::TypeTableGeneration::getCurrent(), pCached ) );
    // 엔진의 레지스트리는 그대로 살아 있으므로 다시 찾으면 같은 객체다.
    SW_EXPECT_TRUE( cache.find( fullyQualifiedName ) == pFound );
}

/**
 * @brief [ReflectionTypeRegistryTest] 타입 캐시 칸은 포인터와 세대를 한 쌍으로만 내준다
 * @details 쓰는 스레드 넷이 세대 `g` 에는 늘 `arr[g]` 를 짝지어 기록하고, 읽는 스레드 둘이 그 사이 세대를 골라 읽는다.
 *          포인터와 세대를 따로 저장하면 겹쳐 쓴 순간 `g` 에 다른 세대의 포인터가 붙는다. 칸이 적중을 낸 경우는 모두 짝이 맞아야 한다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, TypeCacheSlotNeverPairsAGenerationWithAnotherGenerationsValue )
{
    constexpr uint32 kGenerationCount = 8;
    constexpr uint32 kWriterCount     = 4;
    constexpr uint32 kReaderCount     = 2;
    constexpr uint32 kIterationCount  = 20000;

    sw::EnumInfo                    arrInfo[kGenerationCount];
    sw::TypeCacheSlot<sw::EnumInfo> slot;
    sw::atomic<uint32>              mismatchCount{ 0 };

    // 처음 상태는 비어 있다(첫 조회가 찾는다).
    const sw::EnumInfo* pInitial = &arrInfo[1];
    SW_EXPECT_FALSE( slot.tryGet( 0, pInitial ) );
    SW_EXPECT_TRUE( pInitial == &arrInfo[1] );

    sw::vector<sw::thread> listThread;
    for ( uint32 writerIndex = 0; writerIndex < kWriterCount; ++writerIndex )
    {
        listThread.emplace_back( sw::ThreadTestAccess::getKey(), "TestWorker", [&slot, &arrInfo, writerIndex]()
        {
            for ( uint32 iteration = 0; iteration < kIterationCount; ++iteration )
            {
                const uint32 generation = ( iteration + writerIndex ) % kGenerationCount;
                slot.set( generation, &arrInfo[generation] );
            }
        } );
    }
    for ( uint32 readerIndex = 0; readerIndex < kReaderCount; ++readerIndex )
    {
        listThread.emplace_back( sw::ThreadTestAccess::getKey(), "TestWorker", [&slot, &arrInfo, &mismatchCount, readerIndex]()
        {
            for ( uint32 iteration = 0; iteration < kIterationCount; ++iteration )
            {
                const uint32        generation = ( iteration * 3 + readerIndex ) % kGenerationCount;
                const sw::EnumInfo* pValue     = nullptr;
                if ( slot.tryGet( generation, pValue ) == false )
                    continue;
                if ( pValue != &arrInfo[generation] )
                    mismatchCount.fetch_add( 1, std::memory_order_relaxed );
            }
        } );
    }
    for ( sw::thread& worker : listThread )
    {
        worker.join();
    }

    SW_EXPECT_EQUAL( uint32( 0 ), mismatchCount.load() );
    // 마지막 기록은 어느 쓰는 스레드의 것이든 짝이 맞는다.
    for ( uint32 generation = 0; generation < kGenerationCount; ++generation )
    {
        const sw::EnumInfo* pValue = nullptr;
        if ( slot.tryGet( generation, pValue ) )
            SW_EXPECT_TRUE( pValue == &arrInfo[generation] );
    }
}

/**
 * @brief [ReflectionTypeRegistryTest] `TypeInfo` 의 주소는 등록이 아무리 이어져도 고정이다
 * @details 타입 표는 `TypeInfo` 를 `unique_ptr` 로 든다. 밀집 배열에 값으로 들면 커질 때 원소가 옮겨 `findType` 이 내준 포인터가
 *          다음 등록에서 무효가 된다. 200 개를 더 등록해 표를 몇 번 키운 뒤에도 처음 포인터가 그 타입이어야 하고, 내용이 온전해야 한다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, TypeInfoAddressIsStableAcrossRegistrations )
{
    const sw::test::ScopedTestModule scopedModule( "TestStableAddress" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();

    sw::TypeInfo typeFirst;
    typeFirst._name               = sw::hashed_string( "StableFirst" );
    typeFirst._fullyQualifiedName = sw::hashed_string( "swtest::StableFirst" );
    typeFirst._moduleName         = sw::hashed_string( "TestStableAddress" );
    typeFirst._size               = 48;
    sw::TypeRegistryTestAccess::registerClass( registry, typeFirst );
    const sw::TypeInfo* pFirst = registry.findType( sw::hashed_string( "swtest::StableFirst" ) );
    SW_REQUIRE_NOT_NULL( pFirst );

    for ( uint32 index = 0; index < 200; ++index )
    {
        sw::StringBuilder<sw::constant::buffer::kMax64> name;
        name.append( "swtest::StableFiller" ).append( index );
        sw::TypeInfo typeFiller;
        typeFiller._fullyQualifiedName = sw::hashed_string( name.c_str() );
        typeFiller._name               = typeFiller._fullyQualifiedName;
        typeFiller._moduleName         = sw::hashed_string( "TestStableAddress" );
        sw::TypeRegistryTestAccess::registerClass( registry, typeFiller );
    }

    SW_EXPECT_TRUE( registry.findType( sw::hashed_string( "swtest::StableFirst" ) ) == pFirst );
    SW_EXPECT_TRUE( pFirst->_fullyQualifiedName == sw::hashed_string( "swtest::StableFirst" ) );
    SW_EXPECT_EQUAL( size_t( 48 ), pFirst->_size );
    SW_EXPECT_TRUE( pFirst->isAlive() );

    registry.unregisterTypesByModule( "TestStableAddress" );
    SW_EXPECT_NULL( registry.findType( sw::hashed_string( "swtest::StableFirst" ) ) );
    SW_EXPECT_FALSE( pFirst->isAlive() );
    uint32 aliveFillerCount = 0;
    registry.forEachType( [&aliveFillerCount]( const sw::TypeInfo& typeInfo )
    {
        if ( typeInfo._moduleName == sw::hashed_string( "TestStableAddress" ) )
            ++aliveFillerCount;
    } );
    SW_EXPECT_EQUAL( 0u, aliveFillerCount );
}

/**
 * @brief [ReflectionTypeInfoTest] 등록된 모든 비트필드는 이 빌드 구성의 실제 레이아웃에서 앞뒤의 보통 프로퍼티 사이에 있다
 * @details 보통 프로퍼티의 오프셋은 생성 코드가 `offsetof` 로 적어 그 구성의 레이아웃을 따른다. 비트필드는 `offsetof` 를 쓸 수 없어
 *          파서가 libclang 으로 측정한 숫자를 박는데, 파서는 Debug 정의(`SW_DEBUG` · `_DEBUG`)를 모른 채 측정한다 — Debug 에서 커지는 멤버
 *          (`sw::string` 의 경쟁 검사 자리 · 반복자 디버그) 뒤의 비트필드가 엉뚱한 바이트를 가리킬 수 있다 — 씬 로드 · 인스펙터가
 *          그 비트를 쓰면 옆 문자열의 용량 비트를 뒤집는다.
 */
SW_TEST_CASE( ReflectionTypeInfoTest, EveryBitFieldLiesBetweenItsNeighbours )
{
    uint32                 bitFieldCount = 0;
    sw::vector<sw::string> listViolation;
    sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().forEachType( [&bitFieldCount, &listViolation]( const sw::TypeInfo& typeInfo )
    {
        const sw::vector<sw::PropertyInfo>& listProperty    = typeInfo._listProperty;
        const auto                          isPlainProperty = []( const sw::PropertyInfo& property )
        {
            return property._bIsBitField != SW_TRUE && property._pValueAccessor == nullptr;
        };
        for ( size_t index = 0; index < listProperty.size(); ++index )
        {
            const sw::PropertyInfo& bitField = listProperty[index];
            if ( bitField._bIsBitField != SW_TRUE )
                continue;
            ++bitFieldCount;

            sw::StringBuilder<sw::constant::buffer::kMax256> where;
            where.appendFormat( "%#::%# @%#", typeInfo._fullyQualifiedName.c_str(), bitField._name.c_str(), static_cast<uint64>( bitField.getOffset() ) );
            for ( size_t previous = index; previous-- > 0; )
            {
                if ( isPlainProperty( listProperty[previous] ) == false )
                    continue;
                if ( bitField.getOffset() <= listProperty[previous].getOffset() )
                {
                    sw::StringBuilder<sw::constant::buffer::kMax256> violation;
                    violation.appendFormat( "%# is not after %# @%#", where.view(), listProperty[previous]._name.c_str(), static_cast<uint64>( listProperty[previous].getOffset() ) );
                    listViolation.push_back( violation.toString() );
                }
                break;
            }
            for ( size_t next = index + 1; next < listProperty.size(); ++next )
            {
                if ( isPlainProperty( listProperty[next] ) == false )
                    continue;
                if ( bitField.getOffset() >= listProperty[next].getOffset() )
                {
                    sw::StringBuilder<sw::constant::buffer::kMax256> violation;
                    violation.appendFormat( "%# is not before %# @%#", where.view(), listProperty[next]._name.c_str(), static_cast<uint64>( listProperty[next].getOffset() ) );
                    listViolation.push_back( violation.toString() );
                }
                break;
            }
        }
    } );

    sw::string report;
    for ( const sw::string& violation : listViolation )
    {
        report += "\n  ";
        report += violation;
    }
    SW_EXPECT_TRUE( bitFieldCount > 0 ); // 엔진 타입이 등록돼 있어야 이 검사가 무엇을 본다
    SW_EXPECT_TRUE_MSG( listViolation.empty(), report.c_str() );
}

/**
 * @brief [ReflectionTypeInfoTest] Min · Max 는 범위 검사가 읽는 형식(수 · 시각 · 벡터)에만 붙는다. 읽지 못하는 형식(글 · 이름 · 오일러 회전)에 적으면 등록이 멈추는 판정이 false 다
 * @details 범위를 적지 않은 칸은 형식과 상관없이 true 다(음성 대조). 시각은 틱 수 하나, 벡터는 성분마다 읽는다.
 */
SW_TEST_CASE( ReflectionTypeInfoTest, DeclaredRangeNeedsARangeReadableType )
{
    const sw::TypeRegistry& registry   = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const auto              makeRanged = []( const utf8* pTypeName, const bool bRanged )
    {
        sw::PropertyInfo prop( sw::hashed_string( "_value" ), sw::hashed_string( pTypeName ), 0 );
        prop._metadata.edit()._flags = bRanged ? sw::PropertyMetadataFlag::HasMinRange : sw::PropertyMetadataFlag::None;
        return prop;
    };
    SW_EXPECT_TRUE( makeRanged( "UnixMilliseconds", true ).isDeclaredRangeReadable( registry ) );
    SW_EXPECT_TRUE( makeRanged( "MonotonicMilliseconds", true ).isDeclaredRangeReadable( registry ) );
    SW_EXPECT_TRUE( makeRanged( "float3", true ).isDeclaredRangeReadable( registry ) );
    SW_EXPECT_TRUE( makeRanged( "int32", true ).isDeclaredRangeReadable( registry ) );
    SW_EXPECT_FALSE( makeRanged( "hashed_string", true ).isDeclaredRangeReadable( registry ) );
    SW_EXPECT_FALSE( makeRanged( "EulerAngles", true ).isDeclaredRangeReadable( registry ) );
    SW_EXPECT_FALSE( makeRanged( "IDAllocator", true ).isDeclaredRangeReadable( registry ) );
    SW_EXPECT_TRUE( makeRanged( "hashed_string", false ).isDeclaredRangeReadable( registry ) );

    const sw::PropertyInfo time = makeRanged( "UnixMilliseconds", true );
    SW_EXPECT_EQUAL( uint32( 1 ), uint32( time.getRangeComponentCount( sw::ReflectBuiltinOf<sw::UnixMilliseconds>::kIndex ) ) );
    SW_EXPECT_EQUAL( uint32( 3 ), uint32( time.getRangeComponentCount( sw::ReflectBuiltinOf<sw::float3>::kIndex ) ) );
    SW_EXPECT_EQUAL( uint32( 0 ), uint32( time.getRangeComponentCount( sw::ReflectBuiltinOf<sw::string>::kIndex ) ) );

    const sw::UnixMilliseconds openAt{ 1700000000123 };
    float64                    arrComponent[sw::PropertyInfo::kMaxRangeComponentCount]{};
    SW_REQUIRE_EQUAL( uint32( 1 ), uint32( time.readRangeComponents( sw::ReflectBuiltinOf<sw::UnixMilliseconds>::kIndex, &openAt, arrComponent ) ) );
    SW_EXPECT_EQUAL( 1700000000123.0, arrComponent[0] );
}

/**
 * @brief [ReflectionTypeRegistryTest] 별칭 형식 이름(`int`)에 Min 을 단 칸도 등록이 끝난다
 * @details 별칭은 `findBuiltinIndex` 가 레지스트리의 `findType` 으로 푼다. 범위 검사가 등록의 쓰기 잠금 안에 있으면 같은 `spin_lock` 을 다시 잡아
 *          기동이 멈췄다(모든 App 기동이 모듈 형식 등록에서 멈춘 결함). 검사는 잠금 앞에서 돈다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, RangedAliasPropertyRegistersWithoutRelocking )
{
    const sw::test::ScopedTestModule scopedModule( "TestRangedAlias" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();

    sw::PropertyInfo prop( sw::hashed_string( "_count" ), sw::hashed_string( "int" ), 0 );
    prop._metadata.edit()._flags |= sw::PropertyMetadataFlag::HasMinRange;
    sw::TypeInfo type;
    type._name               = sw::hashed_string( "RangedAlias" );
    type._fullyQualifiedName = sw::hashed_string( "swtest::RangedAlias" );
    type._moduleName         = sw::hashed_string( "TestRangedAlias" );
    type._listProperty.push_back( prop );
    sw::TypeRegistryTestAccess::registerClass( registry, std::move( type ) );

    const sw::TypeInfo* pRegistered = registry.findType( sw::hashed_string( "swtest::RangedAlias" ) );
    SW_REQUIRE_NOT_NULL( pRegistered );
    SW_EXPECT_TRUE( pRegistered->_listProperty.front().isDeclaredRangeReadable( registry ) );
    registry.unregisterTypesByModule( "TestRangedAlias" );
}

/**
 * @brief [ReflectionTypeInfoTest] MaxCount 는 길이를 세는 칸(글 · DynamicBitset · 컨테이너)에만 붙는다. 수 · 이름 칸에 적으면 등록이 멈추는 판정이 false 다
 * @details 상한을 적지 않은 칸은 형식과 상관없이 true 다(음성 대조). 글 길이는 바이트 수, DynamicBitset 은 비트 수다.
 */
SW_TEST_CASE( ReflectionTypeInfoTest, DeclaredMaxCountNeedsACountableType )
{
    const sw::TypeRegistry& registry    = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const auto              makeCounted = []( const utf8* pTypeName, const uint32 maxCount )
    {
        sw::PropertyInfo prop( sw::hashed_string( "_value" ), sw::hashed_string( pTypeName ), 0 );
        prop._metadata.edit()._maxCount = maxCount;
        return prop;
    };
    SW_EXPECT_TRUE( makeCounted( "string", 4 ).isDeclaredMaxCountReadable( registry ) );
    SW_EXPECT_TRUE( makeCounted( "DynamicBitset", 4 ).isDeclaredMaxCountReadable( registry ) );
    SW_EXPECT_FALSE( makeCounted( "int32", 4 ).isDeclaredMaxCountReadable( registry ) );
    SW_EXPECT_FALSE( makeCounted( "hashed_string", 4 ).isDeclaredMaxCountReadable( registry ) );
    SW_EXPECT_TRUE( makeCounted( "int32", 0 ).isDeclaredMaxCountReadable( registry ) );

    const sw::string text( "abcde" );
    size_t           length = 0;
    SW_REQUIRE_TRUE( makeCounted( "string", 4 ).readMaxCountLength( sw::ReflectBuiltinIndex::kstring, &text, length ) );
    SW_EXPECT_EQUAL( size_t( 5 ), length );
    const sw::DynamicBitset bits( 9u );
    SW_REQUIRE_TRUE( makeCounted( "DynamicBitset", 4 ).readMaxCountLength( sw::ReflectBuiltinIndex::kNone, &bits, length ) );
    SW_EXPECT_EQUAL( size_t( 9 ), length );
    const int32 number = 3;
    SW_EXPECT_FALSE( makeCounted( "int32", 4 ).readMaxCountLength( sw::ReflectBuiltinIndex::kint32, &number, length ) );
}

/**
 * @brief [ReflectionTypeInfoTest] 한쪽만 적은 범위(`Min = 0`)는 그쪽만 막는다 — 위 경계가 기본값 1 로 따라오지 않는다
 * @details 범위 표시가 하나면 `Min` 만 적어도 `_maxRange` 의 기본값 1 이 함께 나가 인스펙터가 빛의 세기 · 광원 반경 ·
 *          그림자 범위를 1 에서 막는다. 슬라이더는 두 경계가 다 있을 때만이다.
 */
SW_TEST_CASE( ReflectionTypeInfoTest, OneSidedRangeOnlyBoundsThatSide )
{
    const sw::TypeRegistry& registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();

    const sw::TypeInfo* pLight = registry.findType( sw::hashed_string( "sw::LightComponent" ) );
    SW_REQUIRE_NOT_NULL( pLight );
    const sw::PropertyInfo* pIntensity = pLight->findProperty( sw::hashed_string( "_intensity" ) );
    SW_REQUIRE_NOT_NULL( pIntensity );
    SW_EXPECT_TRUE( pIntensity->_metadata->hasFlag( sw::PropertyMetadataFlag::HasMinRange ) );
    SW_EXPECT_TRUE( pIntensity->_metadata->hasFlag( sw::PropertyMetadataFlag::HasMaxRange ) == false );
    SW_EXPECT_FALSE( pIntensity->_metadata->hasFlag( sw::PropertyMetadataFlag::HasMinRange ) && pIntensity->_metadata->hasFlag( sw::PropertyMetadataFlag::HasMaxRange ) );

    const sw::TypeInfo* pSequence = registry.findType( sw::hashed_string( "sw::SequencePlayerComponent" ) );
    SW_REQUIRE_NOT_NULL( pSequence );
    const sw::PropertyInfo* pFPS = pSequence->findProperty( sw::hashed_string( "_framesPerSecond" ) );
    SW_REQUIRE_NOT_NULL( pFPS );
    SW_EXPECT_TRUE( pFPS->_metadata->hasFlag( sw::PropertyMetadataFlag::HasMinRange ) && pFPS->_metadata->hasFlag( sw::PropertyMetadataFlag::HasMaxRange ) );
    SW_EXPECT_NEAR( 1.0f, pFPS->_metadata->_minRange, 1e-4f );
    SW_EXPECT_NEAR( 120.0f, pFPS->_metadata->_maxRange, 1e-4f );
}

/**
 * @brief [ReflectionTypeInfoTest] `describeType` · `describeEnum` 은 등록된 그대로(부모 사슬 · 실제 자리 · 범위 · 열거자 값)를 글로 보여 준다
 * @details 등록 내용을 묻는 창구다. `-gv_dumpReflection` 이 이것을 첫 프레임에 찍는다.
 */
SW_TEST_CASE( ReflectionTypeInfoTest, DescribeTypeShowsTheRegisteredLayout )
{
    const sw::TypeRegistry& registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();

    const sw::string camera = registry.describeType( sw::hashed_string( "CameraComponent" ) );
    for ( const utf8* pExpected : { "TYPE sw::CameraComponent", "parents:", "sw::SceneComponent", "[sw::CameraComponent]", "PROPERTY _fovY : Radians",
                                    "@offset", "Min=5.7", "Max=179.9" } )
    {
        sw::StringBuilder<sw::constant::buffer::kMax4096> message;
        message.appendFormat( "missing: %#\n%#", pExpected, camera );
        SW_EXPECT_TRUE_MSG( camera.find( pExpected ) != sw::string::npos, message.c_str() );
    }

    const sw::string light = registry.describeType( sw::hashed_string( "sw::DirectionalLightComponent" ) );
    SW_EXPECT_TRUE_MSG( light.find( "(bit field)" ) != sw::string::npos, light.c_str() );

    const sw::string role = registry.describeEnum( sw::hashed_string( "CameraRole" ) );
    SW_EXPECT_TRUE_MSG( role.find( "Viewport = 1" ) != sw::string::npos && role.find( "unsigned" ) != sw::string::npos, role.c_str() );

    SW_EXPECT_TRUE( registry.describeType( sw::hashed_string( "NoSuchTypeAnywhere" ) ).find( "is not registered" ) != sw::string::npos );
}

/**
 * @brief [ReflectionTypeInfoTest] 등록된 모든 타입의 부모는 등록돼 있다 — 사슬이 중간에 끊기지 않는다
 * @details 부모(예: `SceneComponent` 의 `Component`)가 리플렉션에 없으면 상속 병합 · `TypeCastUtil::castTo` · "이 타입은 컴포넌트인가" 같은 질문이 사슬
 *          중간에서 멈춘다. 만들 수 없는 기반은 `REFLECT( Abstract )` 로 등록한다.
 */
SW_TEST_CASE( ReflectionTypeInfoTest, EveryReflectedParentIsRegistered )
{
    const sw::TypeRegistry& registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    sw::string              report;
    registry.forEachType( [&registry, &report]( const sw::TypeInfo& typeInfo )
    {
        if ( typeInfo._parentFullyQualifiedName.empty() == false && registry.findType( typeInfo._parentFullyQualifiedName ) == nullptr )
        {
            sw::StringBuilder<sw::constant::buffer::kMax256> line;
            line.appendFormat( "\n  %# : %#", typeInfo._fullyQualifiedName.c_str(), typeInfo._parentFullyQualifiedName.c_str() );
            report += line.view();
        }
    } );
    sw::StringBuilder<sw::constant::buffer::kMax256> message;
    message.appendFormat( "unregistered parents:%#", report );
    SW_EXPECT_TRUE_MSG( report.empty(), message.c_str() );
}

/**
 * @brief [ReflectionTypeRegistryTest] 기반을 다시 등록 · 해제하면 파생 타입의 상속 포함 목록이 따라 바뀐다
 * @details 파생 타입의 `getProperties` 는 부모 프로퍼티를 복사해 캐시한다. 재등록 · 해제가 그 타입 자신의 캐시나 부모 포인터 · 조상 표만
 *          비우면, 다른 모듈의 파생 타입은 핫 리로드 뒤에도 옛 기반의 프로퍼티(옛 오프셋 · 내려간 모듈의 접근자)로 직렬화한다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, DerivedPropertyListFollowsItsBase )
{
    const sw::test::ScopedTestModule scopedModule( "TestMergeBase" );
    const sw::test::ScopedTestModule scopedModule1( "TestMergeDerived" );
    sw::TypeRegistry&                registry     = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const auto                       makeProperty = []( const utf8* pName, size_t offset )
    {
        return sw::PropertyInfo{ sw::hashed_string( pName ), sw::hashed_string( "int32" ), offset };
    };

    sw::TypeInfo base;
    base._name               = sw::hashed_string( "MergeBase" );
    base._fullyQualifiedName = sw::hashed_string( "swtest::MergeBase" );
    base._moduleName         = sw::hashed_string( "TestMergeBase" );
    base._size               = 8;
    base._listProperty       = { makeProperty( "_a", 0 ) };

    sw::TypeInfo derived;
    derived._name                     = sw::hashed_string( "MergeDerived" );
    derived._fullyQualifiedName       = sw::hashed_string( "swtest::MergeDerived" );
    derived._parentFullyQualifiedName = sw::hashed_string( "swtest::MergeBase" );
    derived._moduleName               = sw::hashed_string( "TestMergeDerived" );
    derived._size                     = 12;
    derived._listProperty             = { makeProperty( "_b", 8 ) };

    sw::TypeRegistryTestAccess::registerClass( registry, base );
    sw::TypeRegistryTestAccess::registerClass( registry, derived );
    const sw::TypeInfo* pDerived = registry.findType( sw::hashed_string( "swtest::MergeDerived" ) );
    SW_REQUIRE_NOT_NULL( pDerived );
    SW_EXPECT_EQUAL( 2u, pDerived->getProperties().size() );

    // 기반이 바뀌어 다시 올라온다(핫 리로드). 파생 모듈은 그대로다 — 파생 쪽 목록 · 배치 해시가 새 기반을 본다.
    const uint32 layoutHashBefore = pDerived->getSchemaLayoutHash();
    base._listProperty            = { makeProperty( "_a", 0 ), makeProperty( "_c", 4 ) };
    sw::TypeRegistryTestAccess::registerClass( registry, base );
    SW_EXPECT_EQUAL( 3u, pDerived->getProperties().size() );
    SW_EXPECT_TRUE( layoutHashBefore != pDerived->getSchemaLayoutHash() );
    SW_EXPECT_NOT_NULL( pDerived->findProperty( sw::hashed_string( "_c" ) ) );

    // 기반 모듈만 내려간다 — 파생 쪽 목록에 내려간 모듈의 프로퍼티가 남지 않는다.
    registry.unregisterTypesByModule( "TestMergeBase" );
    SW_EXPECT_EQUAL( 1u, pDerived->getProperties().size() );
    SW_EXPECT_NULL( pDerived->findProperty( sw::hashed_string( "_a" ) ) );
    registry.unregisterTypesByModule( "TestMergeDerived" );
}

/** @brief [ReflectionTypeRegistryTest] `TypeInfo::Scope::Own` 은 선언한 것만, 기본(`WithBase`)은 기반의 프로퍼티 · 메서드 · 이벤트까지 본다 */
SW_TEST_CASE( ReflectionTypeRegistryTest, TypeScopeSeparatesOwnFromInherited )
{
    const sw::test::ScopedTestModule scopedModule( "TestTypeScope" );
    sw::TypeRegistry&                registry   = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const auto                       addMembers = []( sw::TypeInfo& info, const utf8* pProperty, const utf8* pMethod, const utf8* pEvent )
    {
        info._moduleName = sw::hashed_string( "TestTypeScope" );
        info._size       = 8;
        info._listProperty.push_back( sw::PropertyInfo{ sw::hashed_string( pProperty ), sw::hashed_string( "int32" ), 0u } );
        sw::FunctionInfo method;
        method._name     = pMethod;
        method._hashName = sw::hashed_string( pMethod );
        info._listMethod.push_back( method );
        sw::EventInfo event;
        event._name = sw::hashed_string( pEvent );
        info._listEvent.push_back( event );
    };

    sw::TypeInfo base;
    base._name               = sw::hashed_string( "ScopeBase" );
    base._fullyQualifiedName = sw::hashed_string( "swtest::ScopeBase" );
    addMembers( base, "_a", "baseMethod", "_onBase" );
    sw::TypeInfo derived;
    derived._name                     = sw::hashed_string( "ScopeDerived" );
    derived._fullyQualifiedName       = sw::hashed_string( "swtest::ScopeDerived" );
    derived._parentFullyQualifiedName = base._fullyQualifiedName;
    addMembers( derived, "_b", "derivedMethod", "_onDerived" );
    sw::TypeRegistryTestAccess::registerClass( registry, base );
    sw::TypeRegistryTestAccess::registerClass( registry, derived );
    const sw::TypeInfo* pType = registry.findType( sw::hashed_string( "swtest::ScopeDerived" ) );
    SW_REQUIRE_NOT_NULL( pType );

    SW_EXPECT_NOT_NULL( pType->findProperty( sw::hashed_string( "_a" ) ) );
    SW_EXPECT_NULL( pType->findProperty( sw::hashed_string( "_a" ), sw::TypeInfo::Scope::Own ) );
    SW_EXPECT_NOT_NULL( pType->findProperty( sw::hashed_string( "_b" ), sw::TypeInfo::Scope::Own ) );
    SW_EXPECT_NOT_NULL( pType->findMethod( sw::hashed_string( "baseMethod" ) ) );
    SW_EXPECT_NULL( pType->findMethod( sw::hashed_string( "baseMethod" ), sw::TypeInfo::Scope::Own ) );
    SW_EXPECT_NOT_NULL( pType->findMethod( sw::hashed_string( "derivedMethod" ), sw::TypeInfo::Scope::Own ) );
    SW_EXPECT_NOT_NULL( pType->findEvent( sw::hashed_string( "_onBase" ) ) );
    SW_EXPECT_NULL( pType->findEvent( sw::hashed_string( "_onBase" ), sw::TypeInfo::Scope::Own ) );
    SW_EXPECT_NOT_NULL( pType->findEvent( sw::hashed_string( "_onDerived" ), sw::TypeInfo::Scope::Own ) );

    SW_EXPECT_EQUAL( size_t{ 2 }, pType->getProperties().size() );
    SW_EXPECT_EQUAL( size_t{ 1 }, pType->getProperties( sw::TypeInfo::Scope::Own ).size() );
    uint32     ownCount = 0;
    uint32     allCount = 0;
    const auto countOwn = [&ownCount]( const auto& )
    { ++ownCount; };
    const auto countAll = [&allCount]( const auto& )
    { ++allCount; };
    pType->forEachProperty( countOwn, sw::TypeInfo::Scope::Own );
    pType->forEachMethod( countOwn, sw::TypeInfo::Scope::Own );
    pType->forEachEvent( countOwn, sw::TypeInfo::Scope::Own );
    pType->forEachProperty( countAll );
    pType->forEachMethod( countAll );
    pType->forEachEvent( countAll );
    SW_EXPECT_EQUAL( 3u, ownCount );
    SW_EXPECT_EQUAL( 6u, allCount );
}

/**
 * @brief [ReflectionTypeRegistryTest] 쿠킹 배치 해시는 저작 저장이 쓰는 칸의 이름 · 형식(원소 · 키까지)만 본다 — 세이브 역할과 이름 공간 한정 철자는 같은 배치다
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, SchemaLayoutHashFollowsTheAuthoredProperties )
{
    const auto computeHash = []( const utf8* pTypeName, const uint32 flags, const utf8* pElementTypeName )
    {
        sw::PropertyInfo property{ sw::hashed_string( "_value" ), sw::hashed_string( pTypeName ), 0 };
        property._container._elementTypeName = sw::hashed_string( pElementTypeName );
        if ( flags != 0 )
        {
            sw::PropertyMetadata& metadata = property._metadata.edit();
            metadata._flags                = ( ( flags & 1u ) != 0 ? sw::PropertyMetadataFlag::NoSave : sw::PropertyMetadataFlag::None ) |
                                             ( ( flags & 2u ) != 0 ? sw::PropertyMetadataFlag::RuntimeState : sw::PropertyMetadataFlag::None ) |
                                             ( ( flags & 4u ) != 0 ? sw::PropertyMetadataFlag::SaveGame : sw::PropertyMetadataFlag::None );
        }
        sw::TypeInfo info;
        info._name               = sw::hashed_string( "SchemaLayoutHashType" );
        info._fullyQualifiedName = sw::hashed_string( "swtest::SchemaLayoutHashType" );
        info._size               = 8;
        info._listProperty       = { property };
        info.computeDerivedFlags( sw::TypeRegistryTestAccess::makeResolver( sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>() ) );
        return info.getSchemaLayoutHash();
    };
    const uint32 plain = computeHash( "int32", 0u, "" );
    SW_EXPECT_EQUAL( plain, computeHash( "int32", 4u, "" ) ); // 세이브 역할은 쿠킹본이 싣는 칸을 바꾸지 않는다
    SW_EXPECT_TRUE( plain != computeHash( "int32", 1u, "" ) );
    SW_EXPECT_TRUE( plain != computeHash( "int32", 2u, "" ) );
    SW_EXPECT_TRUE( plain != computeHash( "float32", 0u, "" ) );
    SW_EXPECT_TRUE( computeHash( "vector", 0u, "int32" ) != computeHash( "vector", 0u, "float32" ) );
    SW_EXPECT_EQUAL( computeHash( "Foo", 0u, "" ), computeHash( "sw::editor::Foo", 0u, "" ) );
    SW_EXPECT_EQUAL( computeHash( "Ref<editor::Foo, Bar>", 0u, "" ), computeHash( "sw::Ref<Foo,sw::Bar>", 0u, "" ) );
    SW_EXPECT_TRUE( computeHash( "Ref<Foo>", 0u, "" ) != computeHash( "Ref<Bar>", 0u, "" ) );
}

/**
 * @brief [ReflectionTypeRegistryTest] 오래 드는 프로퍼티 참조(`PropertyHandle`)는 선언 타입을 다시 등록하거나 내리면 낡음을 안다 — 매달린 포인터를 주지 않는다
 * @details 파생 타입에서 찾은 기반 프로퍼티는 기반(선언 타입)의 (색인, 세대)로 든다. 파생만 다시 등록해도 기반 참조는 그대로 산다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, PropertyHandleGoesStaleWhenItsDeclaringTypeChanges )
{
    const sw::test::ScopedTestModule scopedModule( "TestHandleBase" );
    const sw::test::ScopedTestModule scopedModule1( "TestHandleDerived" );
    sw::TypeRegistry&                registry     = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const auto                       makeProperty = []( const utf8* pName, size_t offset )
    {
        return sw::PropertyInfo{ sw::hashed_string( pName ), sw::hashed_string( "int32" ), offset };
    };

    sw::TypeInfo base;
    base._name               = sw::hashed_string( "HandleBase" );
    base._fullyQualifiedName = sw::hashed_string( "swtest::HandleBase" );
    base._moduleName         = sw::hashed_string( "TestHandleBase" );
    base._size               = 8;
    base._listProperty       = { makeProperty( "_a", 0 ), makeProperty( "_b", 4 ) };

    sw::TypeInfo derived;
    derived._name                     = sw::hashed_string( "HandleDerived" );
    derived._fullyQualifiedName       = sw::hashed_string( "swtest::HandleDerived" );
    derived._parentFullyQualifiedName = sw::hashed_string( "swtest::HandleBase" );
    derived._moduleName               = sw::hashed_string( "TestHandleDerived" );
    derived._size                     = 12;
    derived._listProperty             = { makeProperty( "_c", 8 ) };

    sw::TypeRegistryTestAccess::registerClass( registry, base );
    sw::TypeRegistryTestAccess::registerClass( registry, derived );
    const sw::TypeInfo* pBase    = registry.findType( sw::hashed_string( "swtest::HandleBase" ) );
    const sw::TypeInfo* pDerived = registry.findType( sw::hashed_string( "swtest::HandleDerived" ) );
    SW_REQUIRE_NOT_NULL( pBase );
    SW_REQUIRE_NOT_NULL( pDerived );
    const sw::PropertyInfo* pB = pDerived->findProperty( sw::hashed_string( "_b" ) );
    const sw::PropertyInfo* pC = pDerived->findProperty( sw::hashed_string( "_c" ) );
    SW_REQUIRE_NOT_NULL( pB );
    SW_REQUIRE_NOT_NULL( pC );

    const sw::PropertyHandle handleB = sw::PropertyHandle::of( *pDerived, *pB );
    const sw::PropertyHandle handleC = sw::PropertyHandle::of( *pDerived, *pC );
    SW_EXPECT_TRUE( handleB._pType == pBase ); // 선언 타입은 기반이다
    SW_EXPECT_EQUAL( 1u, handleB._index );
    SW_EXPECT_TRUE( handleB.find() == pB );
    SW_EXPECT_TRUE( handleC.find() == pC );

    // 파생만 다시 올라온다 — 기반 참조는 산다, 파생 참조는 낡는다.
    sw::TypeRegistryTestAccess::registerClass( registry, derived );
    SW_EXPECT_TRUE( handleB.find() == pB );
    SW_EXPECT_NULL( handleC.find() );

    // 기반이 내려간다 — 기반 참조도 낡는다.
    registry.unregisterTypesByModule( "TestHandleBase" );
    SW_EXPECT_NULL( handleB.find() );
    registry.unregisterTypesByModule( "TestHandleDerived" );
}

/**
 * @brief [ReflectionTypeRegistryTest] 무관한 타입의 등록은 남의 상속 목록을 건드리지 않는다
 * @details 예전에는 등록 한 번마다 모든 타입의 상속 목록(부모 프로퍼티의 사본)을 비워, 무관한 키트 하나가 올라와도 밖에서 든
 *          `const PropertyInfo*` 가 매달렸고 등록이 O(타입²) 였다. 지금은 바뀐 타입과 자손만 다시 짓고, 목록은 선언한 타입의 원소를 가리킨다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, UnrelatedRegistrationKeepsInheritedPropertyPointers )
{
    const sw::test::ScopedTestModule scopedModule( "TestStableBase" );
    const sw::test::ScopedTestModule scopedModule1( "TestStableOther" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();

    sw::TypeInfo base;
    base._name               = sw::hashed_string( "StableBase" );
    base._fullyQualifiedName = sw::hashed_string( "swtest::StableBase" );
    base._moduleName         = sw::hashed_string( "TestStableBase" );
    base._size               = 4;
    base._listProperty       = {
        sw::PropertyInfo{ sw::hashed_string( "_a" ), sw::hashed_string( "int32" ), 0 }
    };
    sw::TypeInfo derived;
    derived._name                     = sw::hashed_string( "StableDerived" );
    derived._fullyQualifiedName       = sw::hashed_string( "swtest::StableDerived" );
    derived._parentFullyQualifiedName = sw::hashed_string( "swtest::StableBase" );
    derived._moduleName               = sw::hashed_string( "TestStableBase" );
    derived._size                     = 4;
    sw::TypeRegistryTestAccess::registerClass( registry, base );
    sw::TypeRegistryTestAccess::registerClass( registry, derived );
    const sw::TypeInfo* pBase    = registry.findType( sw::hashed_string( "swtest::StableBase" ) );
    const sw::TypeInfo* pDerived = registry.findType( sw::hashed_string( "swtest::StableDerived" ) );
    SW_REQUIRE_NOT_NULL( pBase );
    SW_REQUIRE_NOT_NULL( pDerived );
    const sw::PropertyInfo* pHeld = pDerived->findProperty( sw::hashed_string( "_a" ) );
    SW_REQUIRE_NOT_NULL( pHeld );
    SW_EXPECT_TRUE( pHeld == &pBase->_listProperty[0] ); // 사본이 아니라 선언한 타입의 원소다

    sw::TypeInfo other;
    other._name                    = sw::hashed_string( "StableOther" );
    other._fullyQualifiedName      = sw::hashed_string( "swtest::StableOther" );
    other._moduleName              = sw::hashed_string( "TestStableOther" );
    other._size                    = 4;
    const uint64 invalidatesBefore = registry.getInheritedCacheInvalidations();
    sw::TypeRegistryTestAccess::registerClass( registry, other );
    SW_EXPECT_EQUAL( invalidatesBefore + 1, registry.getInheritedCacheInvalidations() ); // 자기 하나만
    SW_EXPECT_TRUE( pDerived->findProperty( sw::hashed_string( "_a" ) ) == pHeld );

    registry.unregisterTypesByModule( "TestStableOther" );
    SW_EXPECT_TRUE( pDerived->findProperty( sw::hashed_string( "_a" ) ) == pHeld );
    registry.unregisterTypesByModule( "TestStableBase" );
}

/**
 * @brief [ReflectionTypeRegistryTest] 같은 타입 · enum 의 재등록(핫 리로드)은 조용하다
 * @details 알리면 이 케이스가 적지 않은 경고로 실패한다 — 짝인 `ShortNameCollisionIsReported` 가 다른 정규 이름의 충돌을 본다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, ReregisteringTheSameTypeIsSilent )
{
    const sw::test::ScopedTestModule scopedModule( "TestShortNameCollision" );
    const TwinNameFactory            factory  = makeTwinNameFactory();
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    sw::TypeRegistryTestAccess::registerClass( registry, factory.makeType( "swtest::left" ) );
    sw::TypeRegistryTestAccess::registerClass( registry, factory.makeType( "swtest::left" ) );
    sw::TypeRegistryTestAccess::registerEnum( registry, factory.makeEnum( "swtest::left" ) );
    sw::TypeRegistryTestAccess::registerEnum( registry, factory.makeEnum( "swtest::left" ) );
    sw::fixed_string<sw::constant::buffer::kMax128> twinName;
    formatstring( twinName, "TwinType%#", factory._suffix );
    SW_EXPECT_NOT_NULL( registry.findType( sw::hashed_string( twinName.c_str() ) ) );
}

/**
 * @brief [ReflectionTypeRegistryTest] 짧은 이름이 겹치는 살아 있는 두 타입 · 두 enum 을 등록하면 나중 것을 거절하고 두 정규 이름을 모두 알린다
 * @details 씬 · 프리팹 · `addComponentByName` 은 짧은 이름으로 찾는다. `a::Foo` 뒤에 `b::Foo` 가 올라 그 이름을 가져가면 옛 씬이 다른 컴포넌트를 만든다.
 *          먼저 것을 두는 것은 `RegistrationList::add` 의 같은 이름 거절과 같은 규칙이다. 핫 리로드는 옛 판을 먼저 내려 겹치지 않는다(아래 테스트).
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, ShortNameCollisionIsReported )
{
    const sw::test::ScopedTestModule scopedModule( "TestShortNameCollision" );
    const TwinNameFactory            factory  = makeTwinNameFactory();
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    sw::TypeRegistryTestAccess::registerClass( registry, factory.makeType( "swtest::left" ) );
    sw::TypeRegistryTestAccess::registerEnum( registry, factory.makeEnum( "swtest::left" ) );

    SW_EXPECT_LOG( "Reflection.TypeShortNameCollision" );
    SW_EXPECT_LOG( "Reflection.EnumShortNameCollision" );
    sw::TypeRegistryTestAccess::registerClass( registry, factory.makeType( "swtest::right" ) );
    sw::TypeRegistryTestAccess::registerEnum( registry, factory.makeEnum( "swtest::right" ) );

    sw::fixed_string<sw::constant::buffer::kMax128> twinName;
    formatstring( twinName, "TwinType%#", factory._suffix );
    const sw::TypeInfo* pByShortName = registry.findType( sw::hashed_string( twinName.c_str() ) );
    SW_REQUIRE_NOT_NULL( pByShortName );
    formatstring( twinName, "swtest::left::TwinType%#", factory._suffix );
    SW_EXPECT_TRUE( pByShortName->_fullyQualifiedName == sw::hashed_string( twinName.c_str() ) );
    formatstring( twinName, "swtest::right::TwinType%#", factory._suffix );
    SW_EXPECT_NOT_NULL( registry.findType( sw::hashed_string( twinName.c_str() ) ) ); // 거절된 쪽도 정규 이름으로는 찾힌다
}

/**
 * @brief [ReflectionTypeRegistryTest] 핫 리로드 차례(옛 모듈의 타입을 내린 뒤 새 판을 올린다)에서는 네임스페이스를 옮긴 새 판이 짧은 이름을 겹침 없이 이어받는다
 * @details 내리기(`unregisterTypesByModule`)가 옛 판을 죽은 판으로 두고 그 짧은 이름 · enum 이름을 지우므로, 새 판은 겹침 로그 없이 그 이름을 받는다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, NamespaceMoveAfterTheOldModuleUnloadsTakesTheShortName )
{
    const sw::test::ScopedTestModule scopedModule( "TestShortNameCollision" );
    const TwinNameFactory            factory  = makeTwinNameFactory();
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    sw::TypeRegistryTestAccess::registerClass( registry, factory.makeType( "swtest::left" ) );
    sw::TypeRegistryTestAccess::registerEnum( registry, factory.makeEnum( "swtest::left" ) );
    registry.unregisterTypesByModule( "TestShortNameCollision" );
    sw::TypeRegistryTestAccess::registerClass( registry, factory.makeType( "swtest::right" ) );
    sw::TypeRegistryTestAccess::registerEnum( registry, factory.makeEnum( "swtest::right" ) );

    sw::fixed_string<sw::constant::buffer::kMax128> twinName;
    formatstring( twinName, "TwinType%#", factory._suffix );
    const sw::TypeInfo* pByShortName = registry.findType( sw::hashed_string( twinName.c_str() ) );
    SW_REQUIRE_NOT_NULL( pByShortName );
    formatstring( twinName, "swtest::right::TwinType%#", factory._suffix );
    SW_EXPECT_TRUE( pByShortName->_fullyQualifiedName == sw::hashed_string( twinName.c_str() ) );

    formatstring( twinName, "TwinEnum%#", factory._suffix );
    const sw::EnumInfo* pEnumByShortName = registry.findEnum( sw::hashed_string( twinName.c_str() ) );
    SW_REQUIRE_NOT_NULL( pEnumByShortName );
    formatstring( twinName, "swtest::right::TwinEnum%#", factory._suffix );
    SW_EXPECT_TRUE( pEnumByShortName->_fullyQualifiedName == sw::hashed_string( twinName.c_str() ) );
}

/**
 * @brief [ReflectionTypeRegistryTest] 32 비트 이름 해시가 같은 두 타입 이름은 등록이 오류를 남기고 해시 표에는 먼저 든 이름만 둔다(타입 찾기는 둘 다 된다)
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, TypeNameHashClashIsReported )
{
    SW_REQUIRE_EQUAL( sw::hashed_string::computeHash( kHashTwinA ), sw::hashed_string::computeHash( kHashTwinB ) );
    const sw::test::ScopedTestModule scopedModule( "TestWireNameClash" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    sw::TypeInfo                     first;
    first._fullyQualifiedName  = sw::hashed_string( kHashTwinA );
    first._moduleName          = sw::hashed_string( "TestWireNameClash" );
    sw::TypeInfo second        = first;
    second._fullyQualifiedName = sw::hashed_string( kHashTwinB );

    sw::TypeRegistryTestAccess::registerClass( registry, first );
    SW_EXPECT_LOG( "Reflection.TypeNameHashClash" );
    sw::TypeRegistryTestAccess::registerClass( registry, second );

    SW_EXPECT_TRUE( registry.findWireTypeNameByHash( sw::hashed_string::computeHash( kHashTwinA ) ) == sw::hashed_string( kHashTwinA ) );
    SW_EXPECT_NOT_NULL( registry.findType( sw::hashed_string( kHashTwinA ) ) );
    SW_EXPECT_NOT_NULL( registry.findType( sw::hashed_string( kHashTwinB ) ) );
}

/**
 * @brief [ReflectionTypeRegistryTest] 한 타입 안의 두 필드 이름이 32 비트 해시가 같으면 등록이 오류를 남긴다 — 바이너리 세이브가 두 필드를 가리지 못한다
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, FieldNameHashClashIsReported )
{
    const sw::test::ScopedTestModule scopedModule( "TestFieldNameClash" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    sw::TypeInfo                     info;
    info._name               = sw::hashed_string( "FieldClashType" );
    info._fullyQualifiedName = sw::hashed_string( "swtest::FieldClashType" );
    info._moduleName         = sw::hashed_string( "TestFieldNameClash" );
    info._size               = 8;
    info._listProperty       = {
        sw::PropertyInfo{sw::hashed_string( kHashTwinA ), sw::hashed_string( "int32" ), 0},
        sw::PropertyInfo{sw::hashed_string( kHashTwinB ), sw::hashed_string( "int32" ), 4},
    };
    SW_EXPECT_LOG( "Reflection.FieldNameHashClash" );
    sw::TypeRegistryTestAccess::registerClass( registry, info );
    SW_EXPECT_NOT_NULL( registry.findType( sw::hashed_string( "swtest::FieldClashType" ) ) );
}

/**
 * @brief [ReflectionTypeRegistryTest] 지운 필드 이름(`RemovedField`)을 새 필드가 다시 쓰거나 그 32 비트 해시를 쓰면 등록이 오류를 남긴다 — 옛 세이브의 값이 새 필드로 읽히지 않게
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, RemovedFieldNameReuseIsReported )
{
    const sw::test::ScopedTestModule scopedModule( "TestRemovedField" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    // 대소문자 무시 FNV-1a 32 비트가 같은 쌍이다(생일 탐색으로 찾았다).
    SW_REQUIRE_EQUAL( sw::hashed_string::computeHash( "fd.key361848" ), sw::hashed_string::computeHash( "fd.key1029844" ) );

    sw::TypeInfo clean;
    clean._name               = sw::hashed_string( "RemovedFieldClean" );
    clean._fullyQualifiedName = sw::hashed_string( "swtest::RemovedFieldClean" );
    clean._moduleName         = sw::hashed_string( "TestRemovedField" );
    clean._size               = 4;
    clean._listProperty       = {
        sw::PropertyInfo{ sw::hashed_string( "_current" ), sw::hashed_string( "int32" ), 0 }
    };
    clean._listRemovedProperty = { sw::hashed_string( "_gone" ) };
    sw::TypeRegistryTestAccess::registerClass( registry, clean ); // 겹치지 않으면 조용하다

    sw::TypeInfo reused          = clean;
    reused._name                 = sw::hashed_string( "RemovedFieldReused" );
    reused._fullyQualifiedName   = sw::hashed_string( "swtest::RemovedFieldReused" );
    reused._listRemovedProperty  = { sw::hashed_string( "_current" ) }; // 같은 철자를 다시 쓴다
    sw::TypeInfo hashTwin        = clean;
    hashTwin._name               = sw::hashed_string( "RemovedFieldHashTwin" );
    hashTwin._fullyQualifiedName = sw::hashed_string( "swtest::RemovedFieldHashTwin" );
    hashTwin._listProperty       = {
        sw::PropertyInfo{ sw::hashed_string( "fd.key361848" ), sw::hashed_string( "int32" ), 0 }
    };
    hashTwin._listRemovedProperty = { sw::hashed_string( "fd.key1029844" ) }; // 해시가 같다
    SW_EXPECT_LOG( "Reflection.FieldNameHashClash" );
    sw::TypeRegistryTestAccess::registerClass( registry, reused );
    sw::TypeRegistryTestAccess::registerClass( registry, hashTwin );
    SW_EXPECT_NOT_NULL( registry.findType( sw::hashed_string( "swtest::RemovedFieldHashTwin" ) ) );
}

/**
 * @brief [ReflectionTypeRegistryTest] 지운 타입 이름(`RemovedType`)은 해시 표에 빈 이름으로 남고, 새 타입이 그 이름 · 해시를 쓰면 등록이 오류를 남긴다
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, RetiredTypeNameReuseIsReported )
{
    const sw::test::ScopedTestModule scopedModule( "TestRetiredType" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    constexpr const utf8*            kRetired = "swtest::retired.k80468";
    constexpr const utf8*            kTwin    = "swtest::retired.k1250800"; // 대소문자 무시 FNV-1a 32 비트가 같다
    SW_REQUIRE_EQUAL( sw::hashed_string::computeHash( kRetired ), sw::hashed_string::computeHash( kTwin ) );

    sw::TypeRegistryTestAccess::registerRetiredTypeName( registry, kRetired ); // 지운 이름은 프로세스 끝까지 남는다 — 다시 돌아도 같은 이름이라 조용하다
    SW_EXPECT_TRUE( registry.findWireTypeNameByHash( sw::hashed_string::computeHash( kRetired ) ).empty() );

    sw::TypeInfo reused;
    reused._fullyQualifiedName = sw::hashed_string( kRetired );
    reused._moduleName         = sw::hashed_string( "TestRetiredType" );
    sw::TypeInfo twin          = reused;
    twin._fullyQualifiedName   = sw::hashed_string( kTwin );
    SW_EXPECT_LOG( "Reflection.TypeNameHashClash" );
    sw::TypeRegistryTestAccess::registerClass( registry, reused );
    sw::TypeRegistryTestAccess::registerClass( registry, twin );
    SW_EXPECT_TRUE( registry.findWireTypeNameByHash( sw::hashed_string::computeHash( kRetired ) ).empty() ); // 옛 태그를 새 타입으로 옮기지 않는다
}

/**
 * @brief [ReflectionTypeRegistryTest] 클래스와 enum 이 같은 짧은 이름을 쓰면 나중 등록이 조용히 이기지 않고 오류다 — 바이너리 태그는 어느 쪽인지 적지 않는다
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, ClassAndEnumWithTheSameNameAreAClash )
{
    const sw::test::ScopedTestModule scopedModule( "TestTypeClash" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    sw::TypeInfo                     type;
    type._name               = sw::hashed_string( "TypeClashTwin" );
    type._fullyQualifiedName = sw::hashed_string( "swtest::left::TypeClashTwin" );
    type._moduleName         = sw::hashed_string( "TestTypeClash" );
    sw::TypeRegistryTestAccess::registerClass( registry, type );

    sw::EnumInfo enumInfo;
    enumInfo._name               = sw::hashed_string( "TypeClashTwin" );
    enumInfo._fullyQualifiedName = sw::hashed_string( "swtest::right::TypeClashTwin" );
    enumInfo._moduleName         = sw::hashed_string( "TestTypeClash" );
    enumInfo._size               = 1;
    SW_EXPECT_LOG( "Reflection.TypeNameHashClash" );
    sw::TypeRegistryTestAccess::registerEnum( registry, enumInfo );
    SW_EXPECT_TRUE( registry.findWireTypeNameByHash( sw::hashed_string::computeHash( "TypeClashTwin" ) ) == sw::hashed_string( "TypeClashTwin" ) ); // 먼저 든 클래스를 지킨다
}

/**
 * @brief [ReflectionTypeRegistryTest] 모듈 하나를 내리면 해시 표에서 그 모듈의 이름만 빠지고, 해시가 같아 거절된 이름을 내려도 남은 모듈의 주인 이름은 그대로다
 * @details 내리기는 해시 표를 다시 짓지 않고 내려가는 이름만 뺀다(모듈 하나 내리기가 전체 타입 수에 비례했다). 빼기가 이름까지 맞춰 보지 않으면
 *          거절된 쌍둥이(`kHashTwinB`)를 내릴 때 남은 모듈의 `kHashTwinA` 가 같이 빠진다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, UnregisteringAModuleErasesOnlyItsWireNames )
{
    const sw::test::ScopedTestModule keepModule( "TestWireIndexKeep" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    sw::TypeInfo                     kept;
    kept._name               = sw::hashed_string( "WireIndexKept" );
    kept._fullyQualifiedName = sw::hashed_string( "swtest::WireIndexKept" );
    kept._moduleName         = sw::hashed_string( "TestWireIndexKeep" );
    sw::TypeRegistryTestAccess::registerClass( registry, kept );
    sw::TypeInfo twinOwner        = kept;
    twinOwner._name               = sw::hashed_string{};
    twinOwner._fullyQualifiedName = sw::hashed_string( kHashTwinA );
    sw::TypeRegistryTestAccess::registerClass( registry, twinOwner );
    {
        const sw::test::ScopedTestModule dropModule( "TestWireIndexDrop" );
        sw::TypeInfo                     dropped = kept;
        dropped._name                            = sw::hashed_string( "WireIndexDropped" );
        dropped._fullyQualifiedName              = sw::hashed_string( "swtest::WireIndexDropped" );
        dropped._moduleName                      = sw::hashed_string( "TestWireIndexDrop" );
        sw::TypeRegistryTestAccess::registerClass( registry, dropped );
        sw::TypeInfo rejectedTwin        = dropped;
        rejectedTwin._name               = sw::hashed_string{};
        rejectedTwin._fullyQualifiedName = sw::hashed_string( kHashTwinB );
        SW_EXPECT_LOG( "Reflection.TypeNameHashClash" );
        sw::TypeRegistryTestAccess::registerClass( registry, rejectedTwin );
        SW_REQUIRE_FALSE( registry.findWireTypeNameByHash( sw::hashed_string::computeHash( "swtest::WireIndexDropped" ) ).empty() );
    }
    SW_EXPECT_TRUE( registry.findWireTypeNameByHash( sw::hashed_string::computeHash( "swtest::WireIndexDropped" ) ).empty() );
    SW_EXPECT_TRUE( registry.findWireTypeNameByHash( sw::hashed_string::computeHash( "WireIndexDropped" ) ).empty() );
    SW_EXPECT_FALSE( registry.findWireTypeNameByHash( sw::hashed_string::computeHash( "swtest::WireIndexKept" ) ).empty() );
    SW_EXPECT_FALSE( registry.findWireTypeNameByHash( sw::hashed_string::computeHash( "WireIndexKept" ) ).empty() );
    SW_EXPECT_TRUE( registry.findWireTypeNameByHash( sw::hashed_string::computeHash( kHashTwinA ) ) == sw::hashed_string( kHashTwinA ) );
}

/**
 * @brief [ReflectionTypeRegistryTest] 별칭이 이미 다른 살아 있는 타입을 가리키면 덮지 않고 오류다 — 같은 타입으로 다시 거는 것(핫 리로드)은 받는다
 * @details 예전에는 조용히 덮어, 그 옛 이름으로 저장된 씬 · 세이브가 다른 타입으로 풀렸다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, TypeAliasDoesNotOverwriteALiveTarget )
{
    const sw::test::ScopedTestModule scopedModule( "TestAliasConflict" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    registerEmptyTestClass( "AliasTargetFirst", "sw::AliasTargetFirst", "TestAliasConflict" );
    registerEmptyTestClass( "AliasTargetSecond", "sw::AliasTargetSecond", "TestAliasConflict" );

    sw::TypeRegistryTestAccess::registerTypeAlias( registry, "sw::AliasConflictOldName", "sw::AliasTargetFirst" );
    sw::TypeRegistryTestAccess::registerTypeAlias( registry, "sw::AliasConflictOldName", "sw::AliasTargetFirst" ); // 같은 타입으로 다시 — 오류가 아니다
    {
        SW_EXPECT_LOG( "Reflection.TypeAliasConflict" );
        sw::TypeRegistryTestAccess::registerTypeAlias( registry, "sw::AliasConflictOldName", "sw::AliasTargetSecond" );
    }
    const sw::TypeInfo* const pResolved = registry.findType( sw::hashed_string( "sw::AliasConflictOldName" ) );
    SW_REQUIRE_NOT_NULL( pResolved );
    SW_EXPECT_TRUE( pResolved->_fullyQualifiedName == sw::hashed_string( "sw::AliasTargetFirst" ) );
}

/**
 * @brief [ReflectionTypeRegistryTest] 이름만 적은 별칭이 만드는 네임스페이스까지 적은 꼴도, 다른 살아 있는 타입의 별칭이면 덮지 않고 오류다
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, QualifiedFormOfATypeAliasDoesNotOverwriteALiveTarget )
{
    const sw::test::ScopedTestModule scopedModule( "TestQualifiedAlias" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    registerEmptyTestClass( "QualifiedAliasFirst", "swtest::QualifiedAliasFirst", "TestQualifiedAlias" );
    registerEmptyTestClass( "QualifiedAliasSecond", "swtest::QualifiedAliasSecond", "TestQualifiedAlias" );
    sw::TypeRegistryTestAccess::registerTypeAlias( registry, "swtest::QualifiedAliasOld", "swtest::QualifiedAliasFirst" );
    {
        SW_EXPECT_LOG( "Reflection.TypeAliasConflict" );
        sw::TypeRegistryTestAccess::registerTypeAlias( registry, "QualifiedAliasOld", "swtest::QualifiedAliasSecond" );
    }
    SW_EXPECT_TRUE( registry.findType( sw::hashed_string( "swtest::QualifiedAliasOld" ) ) == registry.findType( sw::hashed_string( "swtest::QualifiedAliasFirst" ) ) );
    SW_EXPECT_TRUE( registry.findType( sw::hashed_string( "QualifiedAliasOld" ) ) == registry.findType( sw::hashed_string( "swtest::QualifiedAliasSecond" ) ) );
}

/**
 * @brief [ReflectionTypeRegistryTest] 핫 리로드로 이름을 바꾼 타입은 옛 정규 이름의 별칭으로 찾힌다 — 옛 이름의 묘비가 별칭을 가리지 않고, 옛 이름을 부모로 적은 타입도 이어진다
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, AliasOfARenamedTypeIsFoundPastItsTombstone )
{
    const sw::test::ScopedTestModule childModule( "TestRenamedChild" );
    const sw::test::ScopedTestModule scopedModule( "TestRenamedType" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::hashed_string          oldName( "swtest::RenamedTypeOld" );
    sw::TypeInfo                     child;
    child._name                     = sw::hashed_string( "RenamedTypeChild" );
    child._fullyQualifiedName       = sw::hashed_string( "swtest::RenamedTypeChild" );
    child._parentFullyQualifiedName = oldName;
    child._moduleName               = sw::hashed_string( "TestRenamedChild" );
    registerEmptyTestClass( "RenamedTypeOld", oldName.c_str(), "TestRenamedType" );
    sw::TypeRegistryTestAccess::registerClass( registry, child );
    registry.unregisterTypesByModule( "TestRenamedType" );
    SW_EXPECT_NULL( registry.findType( oldName ) );

    registerEmptyTestClass( "RenamedTypeNew", "swtest::RenamedTypeNew", "TestRenamedType" );
    sw::TypeRegistryTestAccess::registerTypeAlias( registry, "RenamedTypeOld", "swtest::RenamedTypeNew" );
    const sw::TypeInfo* const pNew   = registry.findType( sw::hashed_string( "swtest::RenamedTypeNew" ) );
    const sw::TypeInfo* const pChild = registry.findType( sw::hashed_string( "swtest::RenamedTypeChild" ) );
    SW_REQUIRE_NOT_NULL( pNew );
    SW_REQUIRE_NOT_NULL( pChild );
    SW_EXPECT_TRUE( registry.findType( oldName ) == pNew );
    SW_EXPECT_TRUE( pChild->isDerivedFrom( pNew ) );
}

/**
 * @brief [ReflectionTypeRegistryTest] getDerivedTypes · 캐스트는 별칭을 쉬지 않고 거는 쓰기와 함께 돌아도 멈추지 않고 답이 흔들리지 않는다
 * @details 예전에는 사슬 걷기(`getTypeChain`)가 세대가 오를 때마다 부모가 미등록인 타입마다 `findType` 을 잠가, 쉬지 않는 쓰기 잠금과 다투다 Release 에서
 *          시한에 걸렸다. 또 등록이 부모 링크 · 조상 표를 비운 뒤 잠금 밖에서 다시 지어, 그 틈에 읽기가 끊긴 사슬을 보거나 표를 함께 지었다.
 *          지금은 쓰기가 독점 잠금 안에서 링크 · 표를 새 값으로 바로 바꾸고(`TypeRegistry::InheritanceCacheBuilder::rebuild`) 읽기는 잠그지 않는다.
 *          쓰기는 `DummyBase` 에 별칭을 걸어 `DummySubject`(자손)를 매번 다시 잇게 하고, 읽기는 그 사이 파생 검사가 늘 참인지 본다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, DerivedTypesQueryDoesNotNestTheRegistryLock, ._pTags = "slow", ._timeout = sw::Duration::fromSeconds( 60 ) )
{
    sw::TypeRegistry&         registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::TypeInfo* const pBase    = sw::TypeRegistryTestAccess::findType<sw::DummyBase>( registry );
    const sw::TypeInfo* const pDerived = sw::TypeRegistryTestAccess::findType<sw::DummySubject>( registry );
    SW_REQUIRE_NOT_NULL( pBase );
    SW_REQUIRE_NOT_NULL( pDerived );
    sw::atomic<bool> bStop{ false };
    sw::thread       writer( sw::ThreadTestAccess::getKey(), "TestWorker", [&registry, &bStop]()
    {
        while ( bStop.load() == false )
        {
            sw::TypeRegistryTestAccess::registerTypeAlias( registry, "sw::DerivedTypesStressAlias", "sw::SampleTestSubject" ); // 쓰기 잠금 + 세대 올림
            sw::TypeRegistryTestAccess::registerTypeAlias( registry, "sw::DerivedTypesStressBaseAlias", "sw::DummyBase" );     // 자손(DummySubject)의 링크 · 표를 다시 짓게 한다
            // 쉬지 않고 쓰기 잠금을 다시 잡으면 SRW 잠금(푼 스레드가 곧바로 다시 잡는다)의 읽기 쪽이 굶어 시한을 넘긴다 — 이 테스트가 보는 것은 교착 · 사슬 끊김이지
            // 기아가 아니다(실제 별칭 등록은 모듈 로드 때뿐이다). yield 로는 양보되지 않아(2026-11-17 측정: 쓰기 4800 회/초, 읽기 35 바퀴에서 멈춤) 잠깐 잔다.
            sw::MonotonicClock::sleep( sw::Duration::fromMilliseconds( 1 ) );
        }
    } );
    size_t           visitedCount = 0;
    uint32           brokenCount  = 0;
    for ( uint32 round = 0; round < 2000; ++round )
    {
        visitedCount += registry.getDerivedTypes<sw::SampleTestSubject>().size();
        brokenCount += pDerived->isDerivedFrom( pBase ) && pDerived->getTypeChain().size() >= 2 ? 0u : 1u;
    }
    bStop.store( true );
    writer.join();
    SW_EXPECT_EQUAL( size_t( 0 ), visitedCount ); // 파생이 없는 타입 — 답은 비어 있고, 멈추지 않고 여기까지 왔다
    SW_EXPECT_EQUAL( 0u, brokenCount );           // 다시 잇는 동안에도 사슬이 끊기지 않았다
}

/**
 * @brief [ReflectionTypeRegistryTest] 상속 목록 조회는 자손을 다시 잇는 쓰기와 함께 돌아도 멈추지 않고 늘 같은 목록을 본다
 * @details 예전에는 다시 잇기가 독점 잠금 안에서 상속 목록을 비우고 잠금 밖에서 같은 벡터를 다시 채워, 그 틈의 조회가
 *          "짓지 않았다" 로 멈추거나 반쯤 찬 목록을 읽었다. 지금은 잠금 안에서 새 판을 지어 원자 교체하고 옛 판은 레지스트리 수명 동안 산다(`TypeInfo::InheritedPropertySlot`).
 *          쓰기는 `DummyBase` 에 별칭을 걸어 `DummySubject`(자손, 프로퍼티 셋)를 매번 다시 잇게 하고, 읽기는 그 사이 목록 크기와 이름 조회가 늘 맞는지 본다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, InheritedPropertiesStayReadableWhileDescendantsRelink, ._pTags = "slow", ._timeout = sw::Duration::fromSeconds( 60 ) )
{
    sw::TypeRegistry&         registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::TypeInfo* const pDerived = sw::TypeRegistryTestAccess::findType<sw::DummySubject>( registry );
    SW_REQUIRE_NOT_NULL( pDerived );
    const size_t propertyCount = pDerived->getProperties().size();
    SW_REQUIRE_EQUAL( size_t( 3 ), propertyCount );
    sw::atomic<bool> bStop{ false };
    sw::thread       writer( sw::ThreadTestAccess::getKey(), "TestWorker", [&registry, &bStop]()
    {
        while ( bStop.load() == false )
        {
            sw::TypeRegistryTestAccess::registerTypeAlias( registry, "sw::InheritedRelinkStressBaseAlias", "sw::DummyBase" ); // 자손(DummySubject)의 상속 목록을 다시 짓게 한다
            sw::MonotonicClock::sleep( sw::Duration::fromMilliseconds( 1 ) );                                                 // 읽기 쪽 기아를 막는다(DerivedTypesQueryDoesNotNestTheRegistryLock 과 같은 이유)
        }
    } );
    uint32           brokenCount = 0;
    for ( uint32 round = 0; round < 20000; ++round )
    {
        const bool bListIntact = pDerived->getProperties().size() == propertyCount;
        const bool bFound      = pDerived->findProperty( sw::hashed_string( "_hp" ) ) != nullptr;
        brokenCount += bListIntact && bFound ? 0u : 1u;
    }
    bStop.store( true );
    writer.join();
    SW_EXPECT_EQUAL( 0u, brokenCount ); // 다시 짓는 동안에도 목록이 비거나 반쯤 차지 않았다
}

/**
 * @brief [ReflectionTypeRegistryTest] 같은 정규 이름의 재등록은 새 `TypeInfo` 로 판을 바꾸고, 옛 것은 죽은 채 내용 그대로 남는다
 * @details 예전에는 옛 객체에 `operator=` 로 덮어써, 잠금 없이 든 포인터로 목록을 읽던 스레드가 반쯤 옮겨진 벡터를 봤다. 판정 비트는 발행 전에(잠금 안) 구해 둔다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, ReregisteringSwapsInANewTypeInfoAndRetiresTheOld )
{
    const sw::test::ScopedTestModule scopedModule( "TestReregister" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::hashed_string          fullyQualifiedName( "swtest::ReregisterProbe" );

    sw::TypeRegistryTestAccess::registerClass( registry, makeReloadProbeType( 2 ) );
    const sw::TypeInfo* const pOld = registry.findType( fullyQualifiedName );
    SW_REQUIRE_NOT_NULL( pOld );
    SW_EXPECT_TRUE( pOld->hasDerivedFlags() );
    const uint32 typeID = pOld->_typeID;

    sw::TypeRegistryTestAccess::registerClass( registry, makeReloadProbeType( 3 ) );
    const sw::TypeInfo* const pNew = registry.findType( fullyQualifiedName );
    SW_REQUIRE_NOT_NULL( pNew );
    SW_EXPECT_TRUE( pNew != pOld );
    SW_EXPECT_TRUE( pNew->isAlive() );
    SW_EXPECT_EQUAL( typeID, pNew->_typeID ); // 실행 중 색인은 이어진다
    SW_EXPECT_EQUAL( size_t( 3 ), pNew->_listProperty.size() );
    SW_EXPECT_TRUE( pNew->hasDerivedFlags() );
    SW_EXPECT_TRUE( pNew->hasSaveGameProperty() );
    SW_EXPECT_NOT_NULL( pNew->findProperty( sw::hashed_string( "_c" ) ) );

    // 옛 판 — 죽었고, 든 포인터로 읽으면 옛 내용이 온전히 보인다.
    SW_EXPECT_FALSE( pOld->isAlive() );
    SW_EXPECT_EQUAL( size_t( 2 ), pOld->_listProperty.size() );
    SW_EXPECT_EQUAL( size_t( 2 ), pOld->getProperties().size() );
}

/**
 * @brief [ReflectionTypeRegistryTest] 같은 타입을 쉬지 않고 다시 등록하는 동안에도 다른 스레드는 늘 온전한 판을 읽고, 찾은 타입은 늘 판정이 서 있다
 * @details 읽기는 (1) 첫 판을 든 포인터로 목록을 읽고 (2) 이름으로 찾은 지금 판의 목록 크기와 판정(세이브 옵트인)을 본다. 제자리 교체였으면 (1) 이 옮겨지는 벡터를,
 *          잠금 밖 판정이었으면 (2) 가 판정 없는 타입을 봤다.
 */
SW_TEST_CASE( ReflectionTypeRegistryTest, TypeInfoStaysReadableWhileTheSameTypeIsRegisteredAgain, ._pTags = "slow", ._timeout = sw::Duration::fromSeconds( 60 ) )
{
    const sw::test::ScopedTestModule scopedModule( "TestReregister" );
    sw::TypeRegistry&                registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::hashed_string          fullyQualifiedName( "swtest::ReregisterProbe" );
    sw::TypeRegistryTestAccess::registerClass( registry, makeReloadProbeType( 2 ) );
    const sw::TypeInfo* const pHeld = registry.findType( fullyQualifiedName );
    SW_REQUIRE_NOT_NULL( pHeld );

    sw::atomic<bool> bStop{ false };
    sw::thread       writer( sw::ThreadTestAccess::getKey(), "TestWorker", [&registry, &bStop]()
    {
        uint32 round = 0;
        while ( bStop.load() == false )
        {
            sw::TypeRegistryTestAccess::registerClass( registry, makeReloadProbeType( 2 + ( round++ & 1u ) ) );
            sw::MonotonicClock::sleep( sw::Duration::fromMilliseconds( 1 ) ); // 읽기 쪽 기아를 막는다(DerivedTypesQueryDoesNotNestTheRegistryLock 과 같은 이유)
        }
    } );
    uint32           brokenCount = 0;
    for ( uint32 round = 0; round < 20000; ++round )
    {
        const bool          bHeldIntact = pHeld->_listProperty.size() == 2 && pHeld->_listProperty[1]._name == sw::hashed_string( "_b" );
        const sw::TypeInfo* pCurrent    = registry.findType( fullyQualifiedName );
        const size_t        count       = pCurrent != nullptr ? pCurrent->_listProperty.size() : 0;
        const bool          bCurrentOK  = pCurrent != nullptr && ( count == 2 || count == 3 ) && pCurrent->hasDerivedFlags() && pCurrent->hasSaveGameProperty();
        brokenCount += bHeldIntact && bCurrentOK ? 0u : 1u;
    }
    bStop.store( true );
    writer.join();
    SW_EXPECT_EQUAL( 0u, brokenCount );
}

/**
 * @brief [ReflectionTypeInfoTest] 비트 하나를 가리키지 않는 SetBit 함수는 비트필드 찾기가 실패로 알린다
 * @details 서술자 생성자는 이 실패에서 멈춘다(`PropertyInfo( const PropertyDesc& )`). 이 케이스는 실패 판정이 성공으로 새지 않는지만 본다 — 새면 칸이 세이브에서 조용히 빠진다.
 */
SW_TEST_CASE( ReflectionTypeInfoTest, BitFieldResolveFailsWhenSetterTouchesTwoBits )
{
    SW_EXPECT_LOG( "Reflection.BitFieldNotLocated" );
    sw::PropertyInfo twoBits;
    SW_EXPECT_FALSE( PropertyInfoTestAccess::resolveBitField( twoBits, sizeof( uint32 ), []( void* pInstance )
    { *static_cast<uint8*>( pInstance ) = 0x3; } ) );
    SW_EXPECT_EQUAL( uint8{ 0 }, twoBits.getBitMask() );

    sw::PropertyInfo oneBit;
    SW_EXPECT_TRUE( PropertyInfoTestAccess::resolveBitField( oneBit, sizeof( uint32 ), []( void* pInstance )
    { static_cast<uint8*>( pInstance )[1] = 0x4; } ) );
    SW_EXPECT_EQUAL( uint8{ 0x4 }, oneBit.getBitMask() );
    SW_EXPECT_EQUAL( size_t{ 1 }, oneBit.getOffset() );
}

/**
 * @brief [ReflectionTypeInfoTest] 서술자 · 타입 정보가 C++ 정렬을 싣는다 — `ReflectedInstance::create` 가 이 정렬로 블록을 잡는다(`max_align_t` 로 잡으면 AVX 멤버가 어긋난 주소에 지어진다)
 */
SW_TEST_CASE( ReflectionTypeInfoTest, TypeInfoCarriesTypeAlignment )
{
    const sw::TypeDesc desc = sw::TypeDesc::of<Aligned32Sample>( "Aligned32Sample", "swtest::Aligned32Sample", "", "TestAlignment" );
    SW_EXPECT_EQUAL( uint32{ 32 }, desc._alignment );
    const sw::TypeInfo info{ desc };
    SW_EXPECT_EQUAL( uint32{ 32 }, static_cast<uint32>( info._alignment ) );
    const sw::TypeInfo copy{ info };
    SW_EXPECT_EQUAL( uint32{ 32 }, static_cast<uint32>( copy._alignment ) );
}

SW_TEST_FILE_END()
