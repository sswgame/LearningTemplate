// 씬 상태 해시 — 컴포넌트가 접는 상태(회전 · 리플렉션 상태 칸), 실수 정규화(-0.0 · NaN), 순회 순서와 무관한 정렬(NaN 이 있어도).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/Color.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/GameObjectHash.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectValueOps.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestStateSamples.h"
#include "Framework/TestTags.h"
#include "Unit/Engine/World/Object/Component/SceneComponentTestAccess.h"
#include "Unit/Engine/World/Object/Component/StateHashTestComponent.h"
#include "Unit/Engine/World/Object/GameObject/SceneIterationTestAccess.h"

#include <limits>
#include <type_traits>

SW_TEST_FILE_BEGIN( TestSceneStateHash )

using namespace sw;

namespace
{
    SceneComponent* addStateHashTestObject( GameObjectManager& manager, const utf8* pName, const float3& position )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
        pObject->addComponent<SceneComponent>();
        SceneComponent* pRoot = pObject->getComponent<SceneComponent>();
        pRoot->setLocalPosition( position );
        return pRoot;
    }

    // 바이트 길(바이트열 `add`)은 바이트 배열만 받는다. `builder.add( &floatValue, sizeof( floatValue ) )` 는 const float* 가 const uint8* 로 바뀌지 않아
    // 컴파일 오류다. 실수는 정규화하는 값 `add` 로만 들어간다. `add` 는 오버로드라 멤버 주소 대신 호출식으로 본다.
    template <typename TPointer, typename = void>
    struct HasherTakesBytes : std::false_type
    {
    };
    template <typename TPointer>
    struct HasherTakesBytes<TPointer, std::void_t<decltype( std::declval<Hasher&>().add( std::declval<TPointer>(), size_t{ 0 } ) )>> : std::true_type
    {
    };

    bool changeLeafValue( const TypeRegistry& registry, const PropertyInfo& prop, const hashed_string& typeName, void* pValue );

    /**
     * @brief 리플렉션 값 하나를 다른 값으로 바꿉니다(구조체는 바꿀 수 있는 첫 칸, 시퀀스는 원소 하나 더, 고정 배열은 첫 원소). 바꿀 수 없는 형식이면 false 입니다.
     * @details 내장 타입은 표의 State 역할 · Layout 이 정하는 길로 바꾼다(상태 해시가 접는 길과 같은 칸) — 바꿀 수 없으면 실패로 드러난다.
     */
    bool changeStateValue( const TypeRegistry& registry, const PropertyInfo& prop, void* pObject, const hashed_string& typeName, void* pValue )
    {
        if ( prop._bIsBitField == SW_TRUE )
        {
            prop.setValue( pObject, prop.getValue<bool>( pObject ) == false );
            return true;
        }
        if ( prop._bIsContainer == SW_TRUE )
        {
            const ISequenceContainerWrapper* pSequence = prop._container._pWrapper != nullptr ? prop._container._pWrapper->asSequence() : nullptr;
            if ( pSequence == nullptr )
                return false;
            if ( pSequence->isFixedSize() == false )
            {
                pSequence->addDefaultElement( pValue );
                return true;
            }
            // 고정 배열(C 배열 · std::array)은 원소 수가 그대로라 늘려도 해시가 같다. 해시는 원소마다 접으므로 첫 원소를 바꾼다.
            return pSequence->getSize( pValue ) > 0 && changeLeafValue( registry, prop, prop._container._elementTypeName, pSequence->getElement( pValue, 0 ) );
        }
        return changeLeafValue( registry, prop, typeName, pValue );
    }

    /** @brief 칸 @p prop 의 값(시퀀스면 원소) 하나를 바꿉니다. 바꿀 수 없는 형식이면 false 입니다. */
    bool changeLeafValue( const TypeRegistry& registry, const PropertyInfo& prop, const hashed_string& typeName, void* pValue )
    {
        // 내장 타입은 표(`ReflectBuiltins.xxx`)의 State 역할 · Layout 으로 바꾼다 — 상태 해시가 접는 길과 같은 칸이라 형식 이름을 따로 나열하지 않는다.
        const ReflectBuiltinIndex builtinIndex = ReflectBuiltinInfo::findBuiltinIndex( typeName, registry );
        if ( builtinIndex != ReflectBuiltinIndex::kNone )
        {
            const ReflectBuiltinTraits traits = ReflectBuiltinTraitTable::get( builtinIndex );
            if ( traits.hasRole( ReflectBuiltinRole::State ) == false )
                return false;
            bool       bChanged             = false;
            const auto changeFirstComponent = [&bChanged]( auto& component )
            {
                if ( bChanged == false )
                    component = static_cast<std::decay_t<decltype( component )>>( component + 1 );
                bChanged = true;
            };
            if ( ReflectBuiltinInfo::visitStateComponents( builtinIndex, pValue, changeFirstComponent ) )
                return true;
            switch ( builtinIndex ) // 손 처리기 — 목록은 `ReflectBuiltinTraitTable::hasStateHandHandler` 하나다
            {
                case ReflectBuiltinIndex::kbool:
                {
                    *static_cast<bool*>( pValue ) = *static_cast<bool*>( pValue ) == false;
                    return true;
                }
                case ReflectBuiltinIndex::kstring:
                {
                    *static_cast<string*>( pValue ) += "x";
                    return true;
                }
                case ReflectBuiltinIndex::khashed_string:
                {
                    hashed_string&                          label = *static_cast<hashed_string*>( pValue );
                    fixed_string<constant::buffer::kMax256> text;
                    formatstring( text, "%#x", label.c_str() );
                    label = hashed_string( text.c_str() );
                    return true;
                }
                case ReflectBuiltinIndex::kDuration:
                {
                    *static_cast<Duration*>( pValue ) += Duration::fromNanoseconds( 1 );
                    return true;
                }
                case ReflectBuiltinIndex::kTagID:
                {
                    TagID&     tag   = *static_cast<TagID*>( pValue );
                    const bool bTest = tag == test::TestRunner::declareTestTag( "Test.StateHash.First" );
                    tag              = test::TestRunner::declareTestTag( bTest ? "Test.StateHash.Second" : "Test.StateHash.First" );
                    return true;
                }
                default:
                {
                    return false;
                }
            }
        }
        if ( const EnumInfo* pEnum = registry.findEnum( typeName ) )
        {
            pEnum->writeValueToMemory( pValue, pEnum->readValueFromMemory( pValue ) + 1 );
            return true;
        }
        const TypeInfo* pType = registry.findType( typeName );
        if ( pType != nullptr && pType->isStruct() )
        {
            // 상태가 싣는 안쪽 칸(NoSave 가 아닌 칸) 가운데 바꿀 수 있는 첫 칸이다. 첫 칸이 바꿀 수 없는 형식이어도 구조체는 바뀐다.
            for ( const PropertyInfo& inner : pType->getProperties() )
            {
                if ( inner._metadata->hasFlag( PropertyMetadataFlag::NoSave ) == false && changeStateValue( registry, inner, pValue, inner._typeName, inner.getRawPointer( pValue ) ) )
                    return true;
            }
            return false;
        }
        // 값 하나로 싣는 형식(`REFLECT( Value )`)은 함수 표의 바이트 하나를 바꿔 읽힌다.
        if ( pType != nullptr && pType->_pValueOps != nullptr )
        {
            vector<uint8> bytes;
            pType->_pValueOps->_pWriteBinary( pValue, bytes );
            bytes[0]      = static_cast<uint8>( bytes[0] ^ 1u );
            size_t offset = 0;
            return pType->_pValueOps->_pReadBinary( pValue, bytes.data(), bytes.size(), offset );
        }
        // 리플렉션 밖 값 형식(Countdown)은 자기 상태 코덱을 낸다. 해시가 그 바이트를 접으므로 코덱이 받는 바이트 하나를 바꿔 읽힌다.
        // 읽기가 받아도 다시 쓴 바이트가 같으면 값은 그대로라(초기화 전 객체가 머리만 읽는 코덱) 다음 바이트로 간다.
        const StateValueFunction pStateValue = prop.findStateValue();
        if ( pStateValue == nullptr )
            return false;
        vector<uint8> bytes;
        StateIO::writeStateValue( pStateValue, pValue, bytes );
        for ( size_t byteIndex = 0; byteIndex < bytes.size(); ++byteIndex )
        {
            vector<uint8> changed = bytes;
            changed[byteIndex]    = static_cast<uint8>( changed[byteIndex] ^ 1u );
            if ( StateIO::readStateValue( pStateValue, pValue, changed.data(), changed.size() ) )
            {
                vector<uint8> rewritten;
                StateIO::writeStateValue( pStateValue, pValue, rewritten );
                if ( rewritten != bytes )
                    return true;
            }
            (void)StateIO::readStateValue( pStateValue, pValue, bytes.data(), bytes.size() ); // 거절한 코덱이 반쯤 쓴 값을 되돌린다
        }
        // 빈 목록 · 초기화 전 객체는 바이트 하나로는 다른 값이 되지 않는다. 그 형식의 테스트가 등록한 견본 값으로 채운다(`SW_TEST_STATE_SAMPLE`).
        const test::StateSample* pSample = test::StateSample::findStateSample( typeName.view() );
        if ( pSample == nullptr )
            return false;
        pSample->_pFill( pValue );
        vector<uint8> sampled;
        StateIO::writeStateValue( pStateValue, pValue, sampled );
        return sampled != bytes;
    }

    uint64 foldComponentState( const Component& component )
    {
        Hasher builder;
        component.hashCombineState( builder );
        return builder.finish();
    }

    /** @brief State 역할 줄이면 그 형식의 기본값 하나를 `changeStateValue` 로 바꿔 봅니다. State 가 아닌 줄은 형식을 건드리지 않는다(압축 타입은 이름만 선언돼 있다). */
    template <typename T, bool bState>
    bool canChangeStateRow( const TypeRegistry& registry, const hashed_string& typeName )
    {
        if constexpr ( bState )
        {
            T                  value{};
            const PropertyInfo prop( hashed_string( "_value" ), typeName, 0 );
            return changeStateValue( registry, prop, &value, typeName, &value );
        }
        else
        {
            (void)registry;
            (void)typeName;
            return true;
        }
    }
} // namespace

/**
 * @brief [SceneStateHashTest] 실수는 -0.0 과 +0.0 을 같게, NaN 은 페이로드와 무관하게 같게 접는다
 */
SW_TEST_CASE( SceneStateHashTest, BuilderNormalizesSignedZeroAndNan )
{
    Hasher positiveZero;
    positiveZero.add( 0.0f );
    Hasher negativeZero;
    negativeZero.add( -0.0f );
    SW_EXPECT_EQUAL( positiveZero.finish(), negativeZero.finish() );

    Hasher quietNan;
    quietNan.add( std::numeric_limits<float32>::quiet_NaN() );
    Hasher payloadNan;
    payloadNan.add( BitUtil::bitsToFloat( 0xFFC12345u ) );
    SW_EXPECT_EQUAL( quietNan.finish(), payloadNan.finish() );

    Hasher one;
    one.add( 1.0f );
    SW_EXPECT_TRUE( one.finish() != positiveZero.finish() );
}

/**
 * @brief [SceneStateHashTest] 값 하나를 접는 길(`Hasher::addValue`)은 float32 · float64 모두 -0.0 · NaN 을 맞추고, 보통 실수는 비트 그대로 접는다
 * @details 컴포넌트 밖 시뮬레이션(AI 감독 · 일정 · 파괴)도 이 길로 접으므로 비트째 접던 자리에도 같은 규칙이 걸린다.
 */
SW_TEST_CASE( SceneStateHashTest, EveryValueFoldNormalizesSignedZeroAndNan )
{
    const auto foldOne = []( auto value )
    {
        Hasher builder;
        builder.add( value );
        return builder.finish();
    };
    SW_EXPECT_EQUAL( foldOne( 0.0f ), foldOne( -0.0f ) );
    SW_EXPECT_EQUAL( foldOne( std::numeric_limits<float32>::quiet_NaN() ), foldOne( BitUtil::bitsToFloat( 0xFFC12345u ) ) );
    SW_EXPECT_EQUAL( foldOne( 0.0 ), foldOne( -0.0 ) );
    SW_EXPECT_EQUAL( foldOne( std::numeric_limits<float64>::quiet_NaN() ), foldOne( BitUtil::bitsToDouble( 0xFFF0000000012345ull ) ) );
    SW_EXPECT_TRUE( foldOne( 1.0 ) != foldOne( 0.0 ) );

    // 보통 실수는 비트를 바꾸지 않는다 — 바이트로 접던 옛 해시와 같은 값이라 -0 · NaN 이 없는 기록은 그대로 맞는다
    const float32 value = 1.5f;
    SW_EXPECT_EQUAL( foldOne( value ), Hash::compute( reinterpret_cast<const uint8*>( &value ), sizeof( value ) ) );
}

static_assert( HasherTakesBytes<const uint8*>::value, "바이트 배열은 받는다" );
static_assert( HasherTakesBytes<const float32*>::value == false, "실수 주소는 바이트 길로 못 들어간다" );
static_assert( HasherTakesBytes<const float3*>::value == false, "실수가 든 구조체 주소도 못 들어간다" );
static_assert( HasherTakesBytes<const void*>::value == false, "형식을 지운 주소도 못 들어간다" );

/**
 * @brief [SceneStateHashTest] 이름은 소문자로 맞춘 글자로 접혀 철자의 대소문자와 무관하고, 다른 이름과는 갈린다
 */
SW_TEST_CASE( SceneStateHashTest, NameFoldIgnoresCase )
{
    const auto foldName = []( const utf8* pText )
    {
        Hasher builder;
        builder.add( hashed_string( pText ) );
        return builder.finish();
    };
    SW_EXPECT_EQUAL( foldName( "StateHashHero" ), foldName( "statehashhero" ) );
    SW_EXPECT_TRUE( foldName( "StateHashHero" ) != foldName( "StateHashVillain" ) );
    Hasher fromText;
    fromText.add( string_view( "STATEHASHHERO" ), TextCase::IgnoreCase ); // intern 하지 않은 글에서도 같은 값이다(`GameObjectHash::compute`)
    SW_EXPECT_EQUAL( foldName( "StateHashHero" ), fromText.finish() );
    Hasher lowerBytes; // 정본 글자는 소문자 철자의 바이트다 — 이름 찾기용 해시(`getHash`)를 섞지 않는다
    lowerBytes.add( static_cast<uint32>( 13 ) );
    lowerBytes.add( reinterpret_cast<const uint8*>( "statehashhero" ), 13 );
    SW_EXPECT_EQUAL( foldName( "StateHashHero" ), lowerBytes.finish() );
}

/**
 * @brief [SceneStateHashTest] 위치만이 아니라 회전도 해시를 바꾼다 — 되돌리면 같은 값이다
 */
SW_TEST_CASE( SceneStateHashTest, RotationChangesTheHash )
{
    GameObjectManager manager;
    SceneComponent*   pRoot   = addStateHashTestObject( manager, "Turret", float3{ 1.0f, 0.0f, 2.0f } );
    const uint64      initial = GameObjectHash::compute( SceneIterationTestAccess::getKey(), manager );
    pRoot->setLocalRotation( float3{ 0.0f, 0.5f, 0.0f } );
    SW_EXPECT_TRUE( GameObjectHash::compute( SceneIterationTestAccess::getKey(), manager ) != initial );
    pRoot->setLocalRotation( float3{ 0.0f, 0.0f, 0.0f } );
    SW_EXPECT_EQUAL( initial, GameObjectHash::compute( SceneIterationTestAccess::getKey(), manager ) );
    pRoot->setLocalPosition( float3{ 1.0f, -0.0f, 2.0f } );
    SW_EXPECT_EQUAL( initial, GameObjectHash::compute( SceneIterationTestAccess::getKey(), manager ) );
}

/**
 * @brief [SceneStateHashTest] 회전한 부모 아래에서 월드 행렬을 그대로 다시 써도(`setWorldTransform`) 로컬 배율의 비트와 해시가 그대로다. 월드 배율은 계층 배율 곱 그대로 읽힌다
 * @details 행렬을 풀어 얻은 축 길이는 회전하면 몇 ulp 흔들린다. 그 값을 로컬 배율에 되쓰면 카메라 lookAt, 부모 아래 물리 자세 쓰기마다 배율이 끌려가 상태 해시가 갈린다.
 *          회전 셋 가운데 하나라도 축 길이가 흔들리면 고치기 전 코드에서 진다.
 */
SW_TEST_CASE( SceneStateHashTest, WorldTransformRewriteKeepsExactScale )
{
    GameObjectManager manager;
    SceneComponent*   pParent = addStateHashTestObject( manager, "Rig", float3{ 1.0f, 2.0f, 3.0f } );
    SceneComponent*   pChild  = addStateHashTestObject( manager, "Lens", float3{ 0.5f, 0.0f, -1.0f } );
    SW_REQUIRE_NOT_NULL( pParent );
    SW_REQUIRE_NOT_NULL( pChild );
    SW_REQUIRE_TRUE( pChild->attachToComponent( pParent ) );
    pParent->setLocalScale( float3{ 1.5f, 1.5f, 1.5f } );
    const float3 childPosition{ 0.5f, 0.0f, -1.0f };
    const float3 childScale{ 2.0f, 1.0f, 0.5f };
    const float3 exactWorld{ 3.0f, 1.5f, 0.75f };
    const auto   isSameBits = []( const float3& lhs, const float3& rhs ) // float3 의 == 는 허용치 비교라 성분을 그대로 견준다
    { return lhs._x == rhs._x && lhs._y == rhs._y && lhs._z == rhs._z; };
    const float3 arrRotation[] = {
        float3{ 0.3f,  0.7f, 1.1f},
        float3{-2.0f,  0.4f, 2.9f},
        float3{ 1.3f, -0.9f, 0.2f}
    };
    for ( const float3& euler : arrRotation )
    {
        const float3 childRotation{ euler._z, euler._x, euler._y };
        pParent->setLocalRotation( euler );
        pChild->setLocalPosition( childPosition );
        pChild->setLocalRotation( childRotation );
        pChild->setLocalScale( childScale );
        const uint64 before = GameObjectHash::compute( SceneIterationTestAccess::getKey(), manager );

        SW_EXPECT_TRUE( isSameBits( SceneComponentTestAccess::getWorldScale( *pChild ), exactWorld ) );
        float3     position{};
        quaternion rotation{};
        float3     scale{};
        SW_REQUIRE_TRUE( pChild->decomposeWorldMatrix( position, rotation, scale ) );
        SW_EXPECT_TRUE( isSameBits( scale, exactWorld ) );

        pChild->setWorldTransform( pChild->getWorldMatrix() );
        SW_EXPECT_TRUE( isSameBits( pChild->getLocalScale(), childScale ) );
        // 위치 · 회전은 행렬 왕복이라 ulp 가 달라질 수 있어 되돌리고 배율이 든 해시만 본다
        pChild->setLocalPosition( childPosition );
        pChild->setLocalRotation( childRotation );
        SW_EXPECT_EQUAL( before, GameObjectHash::compute( SceneIterationTestAccess::getKey(), manager ) );
    }
}

/**
 * @brief [SceneStateHashTest] NaN 위치의 오브젝트가 있어도 만든 순서와 무관하게 같은 해시다(이름은 만들 때 유일해지므로 정렬은 이름으로 정해지고 실수 비교가 끼지 않는다)
 */
SW_TEST_CASE( SceneStateHashTest, NanPositionIsIndependentOfCreationOrder )
{
#if defined( SW_DO_CHECKS )
    SW_EXPECT_LOG( "SceneComponent.NonFiniteTransform" ); // NaN 위치를 넣는 것이 이 테스트다 — 트랜스폼 입구의 NaN 진단이 이름("CrateB")과 함께 알린다
#endif
    const float32     nan = std::numeric_limits<float32>::quiet_NaN();
    GameObjectManager first;
    addStateHashTestObject( first, "CrateA", float3{ 1.0f, 0.0f, 0.0f } );
    addStateHashTestObject( first, "CrateB", float3{ nan, 0.0f, 0.0f } );
    GameObjectManager second;
    addStateHashTestObject( second, "CrateB", float3{ nan, 0.0f, 0.0f } );
    addStateHashTestObject( second, "CrateA", float3{ 1.0f, 0.0f, 0.0f } );
    SW_EXPECT_EQUAL( GameObjectHash::compute( SceneIterationTestAccess::getKey(), first ), GameObjectHash::compute( SceneIterationTestAccess::getKey(), second ) );
}

/**
 * @brief [SceneStateHashTest] 실행 중에 세운 파생 오브젝트(`GameObject::setTransient`)는 상태가 아니다 — 움직여도 해시가 그대로다
 * @details 외형 조립의 부품은 워커가 끝낸 프레임에 붙어 자리가 실행마다 달랐다(game.shooter_3d.shooter_3d_slice 의 두 번 불러오기 해시). 표시를 지우면 진다.
 */
SW_TEST_CASE( SceneStateHashTest, TransientObjectsAreNotState )
{
    GameObjectManager manager;
    (void)addStateHashTestObject( manager, "Player", float3{ 0.0f, 0.0f, 0.0f } );
    SceneComponent* pPart = addStateHashTestObject( manager, "Helmet", float3{ 0.0f, 1.8f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pPart );
    pPart->getOwner().setTransient( true );
    const uint64 before = GameObjectHash::compute( SceneIterationTestAccess::getKey(), manager );
    pPart->setWorldPosition( float3{ 0.3f, 1.7f, 0.1f } );
    SW_EXPECT_EQUAL( GameObjectHash::compute( SceneIterationTestAccess::getKey(), manager ), before );
    vector<GameObjectHash> listObject;
    GameObjectHash::collectObjects( SceneIterationTestAccess::getKey(), manager, listObject );
    SW_REQUIRE_EQUAL( listObject.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_TRUE( listObject[0]._name == "Player" );
}

/**
 * @brief [SceneStateHashTest] 틱마다 같은 목록에 다시 모아도(리플레이 기록 · 해시 이력) 새 목록에 모은 것과 같다. 오브젝트가 줄면 남은 칸을 버린다.
 * @details 음성 대조: 있는 칸에 덮어쓰고 끝을 자르지 않으면 빠진 오브젝트가 목록 끝에 남아 해시가 갈린다.
 */
SW_TEST_CASE( SceneStateHashTest, ReusedObjectListMatchesAFreshList )
{
    GameObjectManager manager;
    (void)addStateHashTestObject( manager, "ReplayPlayerPawnWithALongName", float3{ 0.0f, 0.0f, 0.0f } );
    SceneComponent* pDoor = addStateHashTestObject( manager, "ReplayDoorObjectWithALongName", float3{ 1.0f, 0.0f, 0.0f } );
    (void)addStateHashTestObject( manager, "ReplayCrateObjectWithALongName", float3{ 2.0f, 0.0f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pDoor );
    vector<GameObjectHash> listReused;
    GameObjectHash::collectObjects( SceneIterationTestAccess::getKey(), manager, listReused );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listReused.size() );

    pDoor->getOwner().setTransient( true ); // 다음 틱에는 오브젝트가 하나 적다
    GameObjectHash::collectObjects( SceneIterationTestAccess::getKey(), manager, listReused );
    vector<GameObjectHash> listFresh;
    GameObjectHash::collectObjects( SceneIterationTestAccess::getKey(), manager, listFresh );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listReused.size() );
    SW_REQUIRE_EQUAL( listFresh.size(), listReused.size() );
    for ( size_t index = 0; index < listFresh.size(); ++index )
    {
        SW_EXPECT_TRUE( listReused[index]._name == listFresh[index]._name );
        SW_EXPECT_EQUAL( listFresh[index]._hash, listReused[index]._hash );
    }
    SW_EXPECT_EQUAL( GameObjectHash::compute( SceneIterationTestAccess::getKey(), manager ), GameObjectHash::fold( listReused ) );
}

/**
 * @brief [StateHashTest] 상태 칸(`RuntimeState`)을 가진 모든 컴포넌트 타입의 모든 상태 칸이 하나씩 바뀔 때마다 해시가 바뀐다 — 새 칸이 해시에서 빠질 수 없다
 * @details 손으로 쓴 `hashCombineState` 만 있던 때는 상태 칸을 더해도 아무것도 지지 않았다. 상태가 아닌 칸(`_tuning`)은 해시를 바꾸지 않는다.
 */
SW_TEST_CASE( StateHashTest, EveryStateFieldChangesTheHash )
{
    const TypeRegistry&   registry   = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
    const TypeInfo*       pComponent = registry.findType( hashed_string( "sw::Component" ) );
    vector<hashed_string> listStateType;
    SW_REQUIRE_NOT_NULL( pComponent );
    registry.forEachType( [&]( const TypeInfo& type )
    {
        const bool bAddableComponent = type.hasFlag( TypeDescFlag::Abstract ) == false && type.isDerivedFrom( pComponent ) && type._addComponent != nullptr;
        if ( bAddableComponent == false )
            return;
        for ( const PropertyInfo& prop : type.getProperties() )
        {
            if ( prop._metadata->hasFlag( PropertyMetadataFlag::RuntimeState ) )
            {
                listStateType.push_back( type._fullyQualifiedName );
                return;
            }
        }
    } );
    SW_REQUIRE_TRUE( VectorUtil::contains( listStateType, hashed_string( "sw::StateHashTestComponent" ) ) );

    for ( const hashed_string& typeName : listStateType )
    {
        const TypeInfo& type = *registry.findType( typeName );
        for ( const PropertyInfo& prop : type.getProperties() )
        {
            if ( prop._metadata->hasFlag( PropertyMetadataFlag::RuntimeState ) == false )
                continue;
            GameObjectManager manager;
            GameObject*       pObject   = manager.createGameObject( hashed_string( "StateHashProbe" ) );
            Component*        pInstance = manager.addComponentByName( pObject, typeName );
            SW_REQUIRE_TRUE_MSG( pInstance != nullptr, typeName.c_str() );
            const uint64 before   = foldComponentState( *pInstance );
            void*        pAddress = static_cast<void*>( pInstance );
            SW_REQUIRE_TRUE_MSG( changeStateValue( registry, prop, pAddress, prop._typeName, prop.getRawPointer( pAddress ) ), prop._name.c_str() );
            SW_EXPECT_TRUE_MSG( foldComponentState( *pInstance ) != before, prop._name.c_str() );
        }
    }

    // 상태가 아닌 칸은 해시를 바꾸지 않는다.
    GameObjectManager       manager;
    GameObject*             pObject = manager.createGameObject( hashed_string( "StateHashProbe" ) );
    StateHashTestComponent* pHashed = static_cast<StateHashTestComponent*>( manager.addComponentByName( pObject, hashed_string( "sw::StateHashTestComponent" ) ) );
    SW_REQUIRE_NOT_NULL( pHashed );
    const uint64 before = foldComponentState( *pHashed );
    pHashed->_tuning += 1.0f;
    SW_EXPECT_EQUAL( foldComponentState( *pHashed ), before );
}

/**
 * @brief [StateHashTest] 내장 표의 Layout 으로 접는 칸(int2 성분)과 손 처리기 칸(hashed_string), 값 형식 칸(GameObjectHandle)이 FATAL 없이 접히고, 값이 같으면 같은 해시다
 * @details hashed_string 상태 칸은 전에는 해시가 접지 못해 FATAL 이었다(상태 직렬화는 실었다) — 두 쪽이 같은 State 역할을 읽는다.
 */
SW_TEST_CASE( StateHashTest, LayoutAndHandHandlerPropertiesFold )
{
    GameObjectManager       manager;
    GameObject*             pObject = manager.createGameObject( hashed_string( "StateHashProbe" ) );
    StateHashTestComponent* pHashed = static_cast<StateHashTestComponent*>( manager.addComponentByName( pObject, hashed_string( "sw::StateHashTestComponent" ) ) );
    SW_REQUIRE_NOT_NULL( pHashed );
    pHashed->_cell         = int2{ 3, -4 };
    pHashed->_label        = hashed_string( "Gate" );
    pHashed->_targetObject = GameObjectHandle::make( 9, 0 );
    const uint64 first     = foldComponentState( *pHashed );
    SW_EXPECT_EQUAL( foldComponentState( *pHashed ), first );

    pHashed->_cell = int2{ -4, 3 }; // 성분 순서가 해시에 든다
    SW_EXPECT_TRUE( foldComponentState( *pHashed ) != first );
    pHashed->_cell = int2{ 3, -4 };
    SW_EXPECT_EQUAL( foldComponentState( *pHashed ), first );
}

/**
 * @brief [StateHashTest] 오브젝트 핸들 칸은 가리키는 오브젝트의 이름으로 접는다. 같은 이름이면 objectID 가 달라도 같은 해시이고, 빈 핸들 · 지워진 대상 · 있는 대상은 서로 다르다
 * @details 키 복원 뒤 세운 오브젝트(버린 픽업)는 기록 때와 다른 id 를 받는다. 그것을 가리키는 상호작용 대상 칸이 id 로 접혀 inventory_replay_read_only 재생이 갈렸다.
 */
SW_TEST_CASE( StateHashTest, ObjectHandleFoldsTheTargetNameNotItsID )
{
    GameObjectManager       recorded;
    GameObject*             pRecordedTarget = recorded.createGameObject( hashed_string( "Pickup" ) );
    StateHashTestComponent* pRecorded       = static_cast<StateHashTestComponent*>( recorded.addComponentByName( recorded.createGameObject( hashed_string( "Player" ) ), hashed_string( "sw::StateHashTestComponent" ) ) );
    GameObjectManager       replayed;
    (void)replayed.createGameObject( hashed_string( "Filler" ) ); // 재생 쪽 발급기가 앞서 있다
    (void)replayed.createGameObject( hashed_string( "Filler2" ) );
    GameObject*             pReplayedTarget = replayed.createGameObject( hashed_string( "Pickup" ) );
    StateHashTestComponent* pReplayed       = static_cast<StateHashTestComponent*>( replayed.addComponentByName( replayed.createGameObject( hashed_string( "Player" ) ), hashed_string( "sw::StateHashTestComponent" ) ) );
    SW_REQUIRE_TRUE( pRecorded != nullptr && pReplayed != nullptr && pRecordedTarget != nullptr && pReplayedTarget != nullptr );
    SW_REQUIRE_TRUE( pRecordedTarget->getObjectID() != pReplayedTarget->getObjectID() );

    const uint64 recordedEmpty = foldComponentState( *pRecorded );
    pRecorded->_targetObject   = pRecordedTarget->getHandle();
    pReplayed->_targetObject   = pReplayedTarget->getHandle();
    SW_EXPECT_EQUAL( foldComponentState( *pRecorded ), foldComponentState( *pReplayed ) );
    SW_EXPECT_TRUE( foldComponentState( *pRecorded ) != recordedEmpty );

    pRecorded->_targetObject = GameObjectHandle::make( pRecordedTarget->getObjectID() + 1000, 0 ); // 매니저에 없는 대상
    const uint64 missing     = foldComponentState( *pRecorded );
    SW_EXPECT_TRUE( missing != recordedEmpty );
    SW_EXPECT_TRUE( missing != foldComponentState( *pReplayed ) );
}

/**
 * @brief [StateHashTest] 오브젝트 핸들 목록은 원소마다 가리키는 오브젝트의 이름으로 접는다 — 개수가 같아도 대상이나 차례가 다르면 해시가 다르다
 */
SW_TEST_CASE( StateHashTest, ObjectHandleListFoldsEveryTarget )
{
    GameObjectManager       manager;
    const GameObjectHandle  first   = manager.createGameObject( hashed_string( "Pickup" ) )->getHandle();
    const GameObjectHandle  second  = manager.createGameObject( hashed_string( "Door" ) )->getHandle();
    StateHashTestComponent* pHashed = static_cast<StateHashTestComponent*>( manager.addComponentByName( manager.createGameObject( hashed_string( "Player" ) ), hashed_string( "sw::StateHashTestComponent" ) ) );
    SW_REQUIRE_NOT_NULL( pHashed );
    pHashed->_listTargetObject = { first, second };
    const uint64 ordered       = foldComponentState( *pHashed );
    pHashed->_listTargetObject = { second, first };
    SW_EXPECT_TRUE( foldComponentState( *pHashed ) != ordered );
    pHashed->_listTargetObject = { first, GameObjectHandle{} };
    SW_EXPECT_TRUE( foldComponentState( *pHashed ) != ordered );
    pHashed->_listTargetObject = { first, second };
    SW_EXPECT_EQUAL( ordered, foldComponentState( *pHashed ) );
}

/**
 * @brief [StateHashTest] 오브젝트 핸들 칸이 접히는 바이트는 적어 둔 기대값 그대로다 — 핸들을 싣는 길을 바꿔도 이미 기록한 리플레이의 해시가 맞는다
 * @details 빈 핸들은 `0`, 매니저에 없는 대상은 `2`, 있는 대상은 `1` 뒤에 이름(길이 u32 와 소문자 글자)이다. 칸이 해시에서 빠지면 셋이 모두 씨앗 값이 된다.
 */
SW_TEST_CASE( StateHashTest, ObjectHandleFoldIsPinned )
{
    GameObjectManager             manager;
    GameObject*                   pTarget = manager.createGameObject( hashed_string( "Pickup" ) );
    StateHashHandleTestComponent* pHashed = static_cast<StateHashHandleTestComponent*>( manager.addComponentByName( manager.createGameObject( hashed_string( "Player" ) ), hashed_string( "sw::StateHashHandleTestComponent" ) ) );
    SW_REQUIRE_TRUE( pTarget != nullptr && pHashed != nullptr );
    SW_EXPECT_EQUAL( uint64{ 0xAF63BD4C8601B7DFull }, foldComponentState( *pHashed ) ); // {0}
    pHashed->_targetObject = GameObjectHandle::make( pTarget->getObjectID() + 1000, 0 );
    SW_EXPECT_EQUAL( uint64{ 0xAF63BF4C8601BB45ull }, foldComponentState( *pHashed ) ); // {2}
    pHashed->_targetObject = pTarget->getHandle();
    SW_EXPECT_EQUAL( uint64{ 0xCABE4D9BBC81166Eull }, foldComponentState( *pHashed ) ); // {1, 6, 0, 0, 0, 'p', 'i', 'c', 'k', 'u', 'p'}
}

/**
 * @brief [StateHashTest] 값 형식의 갈래(내장 · 열거 · 값 함수 표 · 상태 코덱 · 그 시퀀스 · 구조체)마다 접히는 바이트는 적어 둔 기대값 그대로다 — 갈래 판정을 옮겨도 이미 기록한 리플레이의 해시가 맞는다
 * @details 내장은 자기 폭, 열거는 int64, 값 함수 표는 `hashState`, 상태 코덱은 코덱 바이트(길이 없이), 시퀀스는 원소 수 u32 뒤에 원소, 구조체는 안쪽 칸만이다.
 */
SW_TEST_CASE( StateHashTest, EveryValueTypeFoldIsPinned )
{
    GameObjectManager                manager;
    StateHashValueTypeTestComponent* pHashed = static_cast<StateHashValueTypeTestComponent*>( manager.addComponentByName( manager.createGameObject( hashed_string( "Player" ) ), hashed_string( "sw::StateHashValueTypeTestComponent" ) ) );
    SW_REQUIRE_NOT_NULL( pHashed );
    pHashed->_steps         = 7;
    pHashed->_pick          = TestTrailingCountEnum::Gamma;
    pHashed->_value._number = 258;
    pHashed->_cooldown      = Countdown{ Duration::fromMilliseconds( 1250 ) };
    pHashed->_listCooldown  = { Countdown{ Duration::fromSeconds( 1 ) }, Countdown{ Duration::fromSeconds( 2 ) } };
    pHashed->_part._count   = 3;
    pHashed->_part._weight  = 2.5f;

    const uint8 arrFolded[] = {
        0x07, 0x00, 0x00, 0x00,                         // _steps — int32
        0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // _pick — int64
        0x02, 0x01, 0x00, 0x00,                         // _value — hashState 의 int32
        0x00, 0x00, 0xA0, 0x3F,                         // _cooldown — 코덱의 float32
        0x02, 0x00, 0x00, 0x00,                         // _listCooldown — 원소 수
        0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x40, // 원소마다 코덱의 float32
        0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0x40  // _part — 안쪽 칸(int32 · float32)
    };
    SW_EXPECT_EQUAL( Hash::compute( arrFolded, sizeof( arrFolded ) ), foldComponentState( *pHashed ) );
    SW_EXPECT_EQUAL( uint64{ 0x9B75DDF429D45F48ull }, foldComponentState( *pHashed ) );
}

/**
 * @brief [StateHashTest] 표의 State 역할 줄마다 값을 바꾸는 길이 있다 — 상태 칸에 쓸 수 있는 내장 형식이 늘면 테스트의 값 바꾸기도 표에서 따라온다
 */
SW_TEST_CASE( StateHashTest, EveryStateRowCanBeChanged )
{
    const TypeRegistry& registry = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
#define SW_REFLECT_BUILTIN_TYPE( CanonicalName, CppType, ... ) SW_EXPECT_TRUE_MSG( ( canChangeStateRow<CppType, ReflectBuiltinTraitTable::get( ReflectBuiltinIndex::k##CanonicalName ).hasRole( ReflectBuiltinRole::State )>( registry, ReflectBuiltinInfo::getBuiltinTypeName( ReflectBuiltinIndex::k##CanonicalName ) ) ), #CanonicalName );
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
}

SW_TEST_FILE_END()
