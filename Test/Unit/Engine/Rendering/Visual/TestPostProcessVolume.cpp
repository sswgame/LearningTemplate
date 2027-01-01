#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"

#include "Engine/Rendering/Graphics/View/PostProcessSettings.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Rendering/Visual/Component/PostProcessVolumeComponent.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/Component/BlendVolumeComponentTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPostProcessVolume )

using namespace sw;

namespace
{
    /** @struct PostProcessSettingsTestAccess @brief `PostProcessSettings` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PostProcessSettingsTestAccess
    {
        static constexpr const utf8* kBlendColorGradingLUT = "blendColorGradingLUT";

        static void blendColorGradingLUT( PostProcessSettings& inoutValues, const DataPath& target, float32 alpha ) { test::ReflectedMethod<void( PostProcessSettings&, const DataPath&, float32 )>::callStatic<PostProcessSettings>( kBlendColorGradingLUT, inoutValues, target, alpha ); }
    };

    /** @struct PostProcessBlendableTestAccess @brief `PostProcessBlendable` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PostProcessBlendableTestAccess
    {
        static bool hasActive( const vector<PostProcessBlendable>& listBlendable, PostProcessBlendableLocation location )
        {
            return ContainerUtil::containsIf( listBlendable, [location]( const PostProcessBlendable& blendable )
            { return blendable._location == location && blendable.isActive(); } );
        }
    };

    /** @brief 볼륨 하나를 가진 오브젝트를 만듭니다. */
    PostProcessVolumeComponent* addVolume( GameObjectManager& manager, const char* pName, const float3& position )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
        if ( pObject == nullptr )
            return nullptr;
        PostProcessVolumeComponent* pVolume = pObject->addComponent<PostProcessVolumeComponent>();
        if ( pVolume != nullptr )
            pVolume->setLocalPosition( position );
        return pVolume;
    }

    /** @brief 원점을 처음 보는 시점의 값입니다 — 지난 무게가 없어 블렌드 시간 없이 바로 섞인다. */
    PostProcessSettings resolveAtOnce( const GameObjectManager& manager, const PostProcessSettings& base )
    {
        BlendVolumeHistory history;
        return PostProcessVolumeComponent::resolveAt( manager, float3{}, base, history );
    }

    /** @brief 경로 · 무게 · 자리의 블렌더블 하나입니다. 머티리얼 참조는 데이터 읽기와 같은 텍스트 처리기("AssetRef")로 넣는다. */
    PostProcessBlendable makeBlendable( const char* pPath, float32 weight, PostProcessBlendableLocation location )
    {
        PostProcessBlendable blendable;
        blendable._weight   = weight;
        blendable._location = location;
        const bool bParsed  = ValueSerializer::parseTextValue( MutableValueAddress{ &blendable._materialPath }, hashed_string( AssetRefBase::kTypeName ), pPath,
                                                               SerializeContext::getDefault( SerializePurpose::Authoring ) );
        SW_EXPECT_TRUE( bParsed );
        return blendable;
    }

    /** @brief 경로 @p pPath 의 LUT 를 가진 후처리 값입니다(경로는 텍스트 처리기로만 들어간다). */
    PostProcessSettings makeLUTValues( const char* pPath )
    {
        PostProcessSettings values;
        const bool        bParsed = ValueSerializer::parseTextValue( MutableValueAddress{ &values._colorGradingLUT }, hashed_string( "DataPath" ), pPath,
                                                                     SerializeContext::getDefault( SerializePurpose::Authoring ) );
        SW_EXPECT_TRUE( bParsed );
        return values;
    }

    /** @brief 목록에서 @p pPath 항목의 무게입니다. 없으면 -1 입니다. */
    float32 findWeight( const vector<PostProcessBlendable>& listBlendable, const char* pPath )
    {
        for ( const PostProcessBlendable& blendable : listBlendable )
        {
            if ( blendable._materialPath == string_view( pPath ) )
                return blendable._weight;
        }
        return -1.0f;
    }

    /** @brief 모든 값 칸이 기본값과 다른 후처리 값입니다. 수 칸은 리플렉션으로 채워 칸을 더해도 손대지 않는다. */
    PostProcessSettings makeDistinctValues()
    {
        PostProcessSettings values = makeLUTValues( "engine/textures/test/lut_a.dds" );
        values._bloomDirtMask      = makeLUTValues( "engine/textures/test/dirt.dds" )._colorGradingLUT;
        values._toneCurve          = ToneCurve::ACES;
        values._listBlendable.push_back( makeBlendable( "engine/materials/post_process/a.material", 1.0f, PostProcessBlendableLocation::AfterTonemap ) );
        for ( const PropertyInfo& prop : PostProcessSettings::StaticType()->getProperties() )
        {
            if ( prop._typeName.view() == "float32" )
                *prop.getValuePointer<float32>( &values ) += 0.5f;
            else if ( prop._typeName.view() == "float4" )
                prop.getValuePointer<float4>( &values )->_y += 0.5f;
        }
        return values;
    }

    /** @brief 두 후처리 값의 칸 @p prop 이 같은지 나타냅니다. */
    bool isSameValue( const PropertyInfo& prop, const PostProcessSettings& a, const PostProcessSettings& b )
    {
        return PropertySerializer::isPropertyValueEqual( prop, ObjectAddress{ &a }, ObjectAddress{ &b }, SerializeContext::getDefault( SerializePurpose::Snapshot ) );
    }
} // namespace

/**
 * @brief [PostProcessVolumeTest] 덮어쓰기 이름 하나는 그 이름의 값 칸 하나만 바꾼다 — 모든 칸을 하나씩 켜 보고 나머지 칸이 그대로인지 견준다
 * @details 칸을 `PostProcessSettings` 의 어느 자리에 더하거나 옮겨도 성립한다. 새 칸은 여기에 적지 않아도 돌고, 새 형식의 칸은 `makeDistinctValues` 가 채우지 못해 앞 단언이 진다.
 */
SW_TEST_CASE( PostProcessVolumeTest, OverrideNameChangesOnlyItsValue )
{
    const PostProcessSettings neutral;
    const PostProcessSettings distinct = makeDistinctValues();
    for ( const PropertyInfo& overridden : PostProcessSettings::StaticType()->getProperties() )
    {
        SW_EXPECT_FALSE( isSameValue( overridden, neutral, distinct ) );
        PostProcessSettings values = neutral;
        PostProcessSettings::blendOverrides( values, distinct, vector<hashed_string>{ overridden._name }, 1.0f );
        for ( const PropertyInfo& prop : PostProcessSettings::StaticType()->getProperties() )
        {
            SW_EXPECT_TRUE( isSameValue( prop, values, prop._name == overridden._name ? distinct : neutral ) );
        }
    }
}

/** @brief [PostProcessVolumeTest] 덮어쓰기 목록의 차례와 되풀이한 이름은 결과를 바꾸지 않는다 — 모든 칸을 적은 목록은 `blendAll` 과 같고, 빈 이름은 아무것도 섞지 않는다 */
SW_TEST_CASE( PostProcessVolumeTest, OverrideOrderAndRepeatsKeepTheResult )
{
    const PostProcessSettings distinct = makeDistinctValues();
    vector<hashed_string>     listForward;
    for ( const PropertyInfo& prop : PostProcessSettings::StaticType()->getProperties() )
    {
        listForward.push_back( prop._name );
    }
    vector<hashed_string> listReversed;
    for ( size_t index = listForward.size(); index > 0; --index )
    {
        listReversed.push_back( listForward[index - 1] );
        listReversed.push_back( listForward[index - 1] );
        listReversed.push_back( hashed_string{} );
    }

    constexpr float32   kWeight = 0.4f;
    PostProcessSettings all;
    PostProcessSettings forward;
    PostProcessSettings reversed;
    PostProcessSettings::blendAll( all, distinct, kWeight );
    PostProcessSettings::blendOverrides( forward, distinct, listForward, kWeight );
    PostProcessSettings::blendOverrides( reversed, distinct, listReversed, kWeight );
    for ( const PropertyInfo& prop : PostProcessSettings::StaticType()->getProperties() )
    {
        SW_EXPECT_TRUE( isSameValue( prop, all, forward ) );
        SW_EXPECT_TRUE( isSameValue( prop, all, reversed ) );
    }
    SW_EXPECT_NEAR( kWeight, reversed._colorGradingLUTBlendWeight, 1.0e-6f ); // 두 번 섞으면 0.64 다
}

/** @brief [PostProcessVolumeTest] 값 칸에 없는 덮어쓰기 이름은 오류를 남기고 건너뛰며, 나머지 이름은 섞는다 */
SW_TEST_CASE( PostProcessVolumeTest, UnknownOverrideNameIsReported )
{
    PostProcessSettings values;
    PostProcessSettings target;
    target._saturation = 3.0f;
    SW_EXPECT_LOG( "PostProcess.UnknownOverride" );
    PostProcessSettings::blendOverrides( values, target, vector<hashed_string>{ hashed_string( "_noSuchPostProcessValue" ), SW_PROPERTY_NAME( PostProcessSettings, _saturation ).get() }, 1.0f );
    SW_EXPECT_NEAR( 3.0f, values._saturation, 1.0e-6f );
}

/** @brief [PostProcessVolumeTest] 무게는 모양 안 1, 블렌드 반경 동안 1 → 0, 그 밖 0 이고 블렌드 무게를 곱한다. 무한 볼륨은 어디서나 블렌드 무게다 */
SW_TEST_CASE( PostProcessVolumeTest, WeightFallsOffOverBlendRadius )
{
    GameObjectManager           manager;
    PostProcessVolumeComponent* pVolume = addVolume( manager, "Volume", float3{ 10.0f, 0.0f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pVolume );

    pVolume->setVolume( VolumeShape::makeBox( float3{ 2.0f, 2.0f, 2.0f } ), 4.0f, 1.0f, 0.0f );
    SW_EXPECT_NEAR( 1.0f, BlendVolumeComponentTestAccess::computeWeight( *pVolume, float3{ 11.0f, 1.0f, 0.0f } ), 1.0e-5f );
    SW_EXPECT_NEAR( 0.5f, BlendVolumeComponentTestAccess::computeWeight( *pVolume, float3{ 6.0f, 0.0f, 0.0f } ), 1.0e-5f ); // 상자 면(x 8)에서 2 m 밖
    SW_EXPECT_NEAR( 0.0f, BlendVolumeComponentTestAccess::computeWeight( *pVolume, float3{ 4.0f, 0.0f, 0.0f } ), 1.0e-5f ); // 4 m 밖 — 반경 끝

    pVolume->setVolume( VolumeShape::makeSphere( 3.0f ), 2.0f, 0.5f, 0.0f );
    SW_EXPECT_NEAR( 0.5f, BlendVolumeComponentTestAccess::computeWeight( *pVolume, float3{ 10.0f, 0.0f, 0.0f } ), 1.0e-5f );
    SW_EXPECT_NEAR( 0.25f, BlendVolumeComponentTestAccess::computeWeight( *pVolume, float3{ 6.0f, 0.0f, 0.0f } ), 1.0e-5f ); // 구 면에서 1 m 밖

    pVolume->setVolume( VolumeShape::makeBox( float3{ 1.0f, 1.0f, 1.0f } ), 0.0f, 1.0f, 0.0f );
    SW_EXPECT_NEAR( 0.0f, BlendVolumeComponentTestAccess::computeWeight( *pVolume, float3{ 12.0f, 0.0f, 0.0f } ), 1.0e-5f ); // 반경 0 — 밖은 바로 0

    pVolume->setVolume( VolumeShape::makeUnbound(), 0.0f, 0.75f, 0.0f );
    SW_EXPECT_NEAR( 0.75f, BlendVolumeComponentTestAccess::computeWeight( *pVolume, float3{ -1000.0f, 0.0f, 0.0f } ), 1.0e-5f );
}

/** @brief [PostProcessVolumeTest] 볼륨은 켠 칸만 카메라 값 위에 섞고, 겹치면 우선순위가 높은 것이 마지막에 덮는다. 꺼진 칸은 카메라 값 그대로다 */
SW_TEST_CASE( PostProcessVolumeTest, ResolveBlendsOverriddenPropertiesByPriority )
{
    GameObjectManager           manager;
    PostProcessVolumeComponent* pLow  = addVolume( manager, "Low", float3{} );
    PostProcessVolumeComponent* pHigh = addVolume( manager, "High", float3{} );
    SW_REQUIRE_NOT_NULL( pLow );
    SW_REQUIRE_NOT_NULL( pHigh );

    PostProcessSettings camera;
    camera._saturation = 0.5f;
    camera._contrast   = 1.5f;

    PostProcessSettings lowValues;
    lowValues._saturation        = 2.0f;
    lowValues._vignetteIntensity = 1.0f;
    pLow->setSettings( lowValues, { SW_PROPERTY_NAME( PostProcessSettings, _saturation ), SW_PROPERTY_NAME( PostProcessSettings, _vignetteIntensity ) } );
    pLow->setVolume( VolumeShape::makeUnbound(), 0.0f, 1.0f, 5.0f );

    PostProcessSettings highValues;
    highValues._saturation = 0.0f;
    pHigh->setSettings( highValues, { SW_PROPERTY_NAME( PostProcessSettings, _saturation ) } );
    pHigh->setVolume( VolumeShape::makeUnbound(), 0.0f, 0.5f, 10.0f );

    // 우선순위 5 가 먼저(채도 2, 비네트 1), 10 이 반 무게로 그 위(채도 2 → 0 의 절반 = 1). 대비는 아무도 켜지 않아 카메라 값이다.
    const PostProcessSettings resolved = resolveAtOnce( manager, camera );
    SW_EXPECT_NEAR( 1.0f, resolved._saturation, 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, resolved._vignetteIntensity, 1.0e-5f );
    SW_EXPECT_NEAR( 1.5f, resolved._contrast, 1.0e-5f );

    // 우선순위를 뒤집으면 높은 쪽(이제 Low)이 마지막에 덮는다: 채도 0.5 → 0 의 절반 0.25, 그 위 2 로 끝까지 = 2.
    pHigh->setVolume( VolumeShape::makeUnbound(), 0.0f, 0.5f, 1.0f );
    const PostProcessSettings swapped = resolveAtOnce( manager, camera );
    SW_EXPECT_NEAR( 2.0f, swapped._saturation, 1.0e-5f );
}

/**
 * @brief [PostProcessVolumeTest] 시점이 드나들면 무게가 블렌드 시간에 걸쳐 따라가고, 컷 · 새로 생긴 볼륨 · 멈춘 시간은 기다리지 않는다
 * @details 시각은 세계 시계다. 변이: 무게를 시간으로 옮기지 않으면 0.25 초 단언이, `reset` 이 지난 무게를 남기면 컷 단언이 진다.
 */
SW_TEST_CASE( PostProcessVolumeTest, WeightFollowsOverBlendTime )
{
    GameObjectManager                 manager;
    PostProcessVolumeComponent* const pVolume = addVolume( manager, "Room", float3{} );
    SW_REQUIRE_NOT_NULL( pVolume );
    PostProcessSettings values;
    values._contrast = 2.0f;
    pVolume->setSettings( values, { SW_PROPERTY_NAME( PostProcessSettings, _contrast ) } );
    pVolume->setVolume( VolumeShape::makeBox( float3{ 1.0f, 1.0f, 1.0f } ), 0.0f, 1.0f, 0.0f );
    pVolume->setBlendTime( Duration::fromMilliseconds( 500 ) );

    const PostProcessSettings camera;
    const float3              outside{ 10.0f, 0.0f, 0.0f };
    constexpr float32         kQuarter = 0.25f;
    const auto                lerpedAt = [&camera]( float32 weight ) { return camera._contrast + ( 2.0f - camera._contrast ) * weight; };
    BlendVolumeHistory        history;
    SW_EXPECT_NEAR( lerpedAt( 0.0f ), PostProcessVolumeComponent::resolveAt( manager, outside, camera, history )._contrast, 1.0e-5f );

    manager.getTimeClocks().beginFrame( GameSeconds{ kQuarter } );
    SW_EXPECT_NEAR( lerpedAt( 0.5f ), PostProcessVolumeComponent::resolveAt( manager, float3{}, camera, history )._contrast, 1.0e-4f );
    manager.getTimeClocks().beginFrame( GameSeconds{ kQuarter } );
    SW_EXPECT_NEAR( lerpedAt( 1.0f ), PostProcessVolumeComponent::resolveAt( manager, float3{}, camera, history )._contrast, 1.0e-4f );

    // 나가면 상자 밖(거리 무게 0)에서도 같은 빠르기로 물러난다
    manager.getTimeClocks().beginFrame( GameSeconds{ kQuarter } );
    SW_EXPECT_NEAR( lerpedAt( 0.5f ), PostProcessVolumeComponent::resolveAt( manager, outside, camera, history )._contrast, 1.0e-4f );

    // 시간이 흐르지 않으면(정지 · 편집) 바로 목표다
    SW_EXPECT_NEAR( lerpedAt( 0.0f ), PostProcessVolumeComponent::resolveAt( manager, outside, camera, history )._contrast, 1.0e-5f );

    // 컷은 지난 무게를 버린다
    manager.getTimeClocks().beginFrame( GameSeconds{ kQuarter } );
    history.reset();
    SW_EXPECT_NEAR( lerpedAt( 1.0f ), PostProcessVolumeComponent::resolveAt( manager, float3{}, camera, history )._contrast, 1.0e-5f );

    // 새로 선 볼륨(레이어 · 능력 연출)은 기다리지 않는다
    PostProcessVolumeComponent* const pCue = addVolume( manager, "Cue", float3{} );
    SW_REQUIRE_NOT_NULL( pCue );
    values._contrast = 3.0f;
    pCue->setSettings( values, { SW_PROPERTY_NAME( PostProcessSettings, _contrast ) } );
    pCue->setVolume( VolumeShape::makeUnbound(), 0.0f, 1.0f, 1.0f );
    manager.getTimeClocks().beginFrame( GameSeconds{ kQuarter } );
    SW_EXPECT_NEAR( 3.0f, PostProcessVolumeComponent::resolveAt( manager, float3{}, camera, history )._contrast, 1.0e-5f );
}

/** @brief [PostProcessVolumeTest] 볼륨의 후처리 머티리얼은 더해진다 — 같은 (경로, 자리) 는 무게를 섞고, 새 항목은 볼륨 무게로 들어오며, 카메라의 항목은 남는다 */
SW_TEST_CASE( PostProcessVolumeTest, VolumeBlendablesAddByWeight )
{
    vector<PostProcessBlendable> list;
    list.push_back( makeBlendable( "engine/materials/post_process/a.material", 1.0f, PostProcessBlendableLocation::AfterTonemap ) );
    vector<PostProcessBlendable> listVolume;
    listVolume.push_back( makeBlendable( "engine/materials/post_process/a.material", 0.0f, PostProcessBlendableLocation::AfterTonemap ) );
    listVolume.push_back( makeBlendable( "engine/materials/post_process/b.material", 0.8f, PostProcessBlendableLocation::BeforeTonemap ) );
    PostProcessBlendable::blendList( list, listVolume, 0.5f, false );
    SW_EXPECT_NEAR( 0.5f, findWeight( list, "engine/materials/post_process/a.material" ), 1.0e-5f ); // 1 → 0 의 절반
    SW_EXPECT_NEAR( 0.4f, findWeight( list, "engine/materials/post_process/b.material" ), 1.0e-5f ); // 0 → 0.8 의 절반
    SW_EXPECT_TRUE( PostProcessBlendableTestAccess::hasActive( list, PostProcessBlendableLocation::BeforeTonemap ) );
    SW_EXPECT_FALSE( PostProcessBlendableTestAccess::hasActive( list, PostProcessBlendableLocation::ReplacingTonemap ) );

    // 같은 경로라도 자리가 다르면 다른 항목이다. 무게가 0 이 된 항목은 지워진다.
    vector<PostProcessBlendable> listOff;
    listOff.push_back( makeBlendable( "engine/materials/post_process/a.material", 0.0f, PostProcessBlendableLocation::AfterTonemap ) );
    PostProcessBlendable::blendList( list, listOff, 1.0f, false );
    SW_EXPECT_NEAR( -1.0f, findWeight( list, "engine/materials/post_process/a.material" ), 1.0e-5f );
    SW_EXPECT_NEAR( 0.4f, findWeight( list, "engine/materials/post_process/b.material" ), 1.0e-5f );
}

/** @brief [PostProcessVolumeTest] 포즈 블렌드는 앞 카메라에만 있던 머티리얼을 넘어가는 만큼 줄인다 — 다 넘어가면 사라진다 */
SW_TEST_CASE( PostProcessVolumeTest, PoseBlendFadesMissingBlendables )
{
    PostProcessSettings from;
    from._listBlendable.push_back( makeBlendable( "engine/materials/post_process/a.material", 1.0f, PostProcessBlendableLocation::AfterTonemap ) );
    PostProcessSettings to;
    to._listBlendable.push_back( makeBlendable( "engine/materials/post_process/b.material", 1.0f, PostProcessBlendableLocation::AfterTonemap ) );
    const PostProcessSettings quarter = PostProcessSettings::blend( from, to, 0.25f );
    SW_EXPECT_NEAR( 0.75f, findWeight( quarter._listBlendable, "engine/materials/post_process/a.material" ), 1.0e-5f );
    SW_EXPECT_NEAR( 0.25f, findWeight( quarter._listBlendable, "engine/materials/post_process/b.material" ), 1.0e-5f );
    const PostProcessSettings full = PostProcessSettings::blend( from, to, 1.0f );
    SW_EXPECT_NEAR( -1.0f, findWeight( full._listBlendable, "engine/materials/post_process/a.material" ), 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, findWeight( full._listBlendable, "engine/materials/post_process/b.material" ), 1.0e-5f );
}

/** @brief [PostProcessVolumeTest] 볼륨은 목록 칸을 켜야 머티리얼을 더한다 — 켜지 않은 볼륨은 카메라 목록 그대로다 */
SW_TEST_CASE( PostProcessVolumeTest, VolumeBlendablesNeedTheOverride )
{
    GameObjectManager           manager;
    PostProcessVolumeComponent* pVolume = addVolume( manager, "Volume", float3{} );
    SW_REQUIRE_NOT_NULL( pVolume );
    PostProcessSettings values;
    values._listBlendable.push_back( makeBlendable( "engine/materials/post_process/a.material", 1.0f, PostProcessBlendableLocation::BeforeTonemap ) );
    pVolume->setSettings( values, {} );
    pVolume->setVolume( VolumeShape::makeUnbound(), 0.0f, 1.0f, 0.0f );
    SW_EXPECT_TRUE( resolveAtOnce( manager, PostProcessSettings{} )._listBlendable.empty() );

    pVolume->setSettings( values, { SW_PROPERTY_NAME( PostProcessSettings, _listBlendable ) } );
    const PostProcessSettings resolved = resolveAtOnce( manager, PostProcessSettings{} );
    SW_EXPECT_NEAR( 1.0f, findWeight( resolved._listBlendable, "engine/materials/post_process/a.material" ), 1.0e-5f );
}

/** @brief [PostProcessVolumeTest] 포즈 블렌드는 모든 칸을 섞고, 레터박스는 한쪽에만 있으면 절반에서 바꾼다 */
SW_TEST_CASE( PostProcessVolumeTest, BlendMixesEveryFieldAndStepsLetterbox )
{
    PostProcessSettings from;
    PostProcessSettings to;
    to._exposureCompensation        = 2.0f;
    to._letterboxAspectRatio        = 2.39f;
    const PostProcessSettings quarter = PostProcessSettings::blend( from, to, 0.25f );
    SW_EXPECT_NEAR( 0.5f, quarter._exposureCompensation, 1.0e-5f );
    SW_EXPECT_NEAR( 0.0f, quarter._letterboxAspectRatio, 1.0e-5f );
    const PostProcessSettings half = PostProcessSettings::blend( from, to, 0.5f );
    SW_EXPECT_NEAR( 2.39f, half._letterboxAspectRatio, 1.0e-5f );

    from._letterboxAspectRatio   = 1.85f;
    const PostProcessSettings both = PostProcessSettings::blend( from, to, 0.5f );
    SW_EXPECT_NEAR( ( 1.85f + 2.39f ) * 0.5f, both._letterboxAspectRatio, 1.0e-5f );
}

/** @brief [PostProcessVolumeTest] 겹친 볼륨의 LUT 는 절반에서 바뀌지 않고 두 장이 무게로 섞인다 — 같은 LUT 는 무게를 합치고, 셋째가 오면 가장 가벼운 것을 버리고, 다 넘어가면 한 장이 된다 */
SW_TEST_CASE( PostProcessVolumeTest, ColorGradingLUTsBlendByWeight )
{
    const PostProcessSettings lutA = makeLUTValues( "engine/textures/test/lut_a.dds" );
    const PostProcessSettings lutB = makeLUTValues( "engine/textures/test/lut_b.dds" );
    const PostProcessSettings lutC = makeLUTValues( "engine/textures/test/lut_c.dds" );

    PostProcessSettings values = lutA;
    PostProcessSettingsTestAccess::blendColorGradingLUT( values, lutB._colorGradingLUT, 0.3f );
    SW_EXPECT_TRUE( values._colorGradingLUT == string_view( "engine/textures/test/lut_a.dds" ) );
    SW_EXPECT_TRUE( values._colorGradingLUTBlend == string_view( "engine/textures/test/lut_b.dds" ) );
    SW_EXPECT_NEAR( 0.3f, values._colorGradingLUTBlendWeight, 1.0e-6f );

    // 같은 둘째 LUT 쪽으로 더 — A 0.7 × 0.5 = 0.35, B 0.3 × 0.5 + 0.5 = 0.65.
    PostProcessSettings sameTarget = values;
    PostProcessSettingsTestAccess::blendColorGradingLUT( sameTarget, lutB._colorGradingLUT, 0.5f );
    SW_EXPECT_NEAR( 0.65f, sameTarget._colorGradingLUTBlendWeight, 1.0e-5f );

    // 셋째 LUT C 를 0.5 로 — A 0.35 · B 0.15 · C 0.5 라 B 를 버리고 C / (A + C) = 0.5 / 0.85.
    PostProcessSettings third = values;
    PostProcessSettingsTestAccess::blendColorGradingLUT( third, lutC._colorGradingLUT, 0.5f );
    SW_EXPECT_TRUE( third._colorGradingLUT == string_view( "engine/textures/test/lut_a.dds" ) );
    SW_EXPECT_TRUE( third._colorGradingLUTBlend == string_view( "engine/textures/test/lut_c.dds" ) );
    SW_EXPECT_NEAR( 0.5f / 0.85f, third._colorGradingLUTBlendWeight, 1.0e-5f );

    // 다 넘어가면 둘째가 첫 칸이 되고 짝이 비워진다.
    PostProcessSettings full = values;
    PostProcessSettingsTestAccess::blendColorGradingLUT( full, lutB._colorGradingLUT, 1.0f );
    SW_EXPECT_TRUE( full._colorGradingLUT == string_view( "engine/textures/test/lut_b.dds" ) );
    SW_EXPECT_FALSE( full._colorGradingLUTBlend.isSet() );
    SW_EXPECT_NEAR( 0.0f, full._colorGradingLUTBlendWeight, 0.0f );

    // 빈 경로(항등 LUT)도 한 장으로 센다 — LUT 없는 볼륨 쪽으로 0.4 면 둘째(항등) 무게 0.4.
    PostProcessSettings toIdentity = lutA;
    PostProcessSettingsTestAccess::blendColorGradingLUT( toIdentity, PostProcessSettings{}._colorGradingLUT, 0.4f );
    SW_EXPECT_FALSE( toIdentity._colorGradingLUTBlend.isSet() );
    SW_EXPECT_NEAR( 0.4f, toIdentity._colorGradingLUTBlendWeight, 1.0e-6f );
}

SW_TEST_FILE_END()
