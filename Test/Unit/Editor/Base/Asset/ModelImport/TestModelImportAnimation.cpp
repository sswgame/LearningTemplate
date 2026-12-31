// ModelImportAnimation — 채널 키 시각 검사(유한 · 순증가 · 상한), 표본 구간 상한, 모프 가중치 곡선 읽기와 키 줄이기, 클립 곁 데이터(`.clips.json`)의 형식 오류.
#include "pch.h"

#define SW_TEST_INTERNAL // 형식 왕복 도우미(`FormatRoundTripTestUtil`)가 엔진 서비스(`TypeRegistry`)를 직접 쓴다

#include "Core/Base/expected.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"

#include "Editor/Base/Asset/ModelImport/ModelImportAnimation.h"
#include "Editor/Base/Asset/ModelImport/ModelImporter.h"

#include "Engine/Animation/Codec/IAnimationCodec.h"
#include "Engine/Animation/Skeletal/Skeleton.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/FormatRoundTripTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestModelImportAnimation )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct ModelImportAnimationTestAccess @brief `ModelImportAnimation` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ModelImportAnimationTestAccess
    {
        static constexpr const utf8* kTryCountSampleIntervals = "tryCountSampleIntervals";
        static constexpr const utf8* kReadChannel = "readChannel";

        static optional<uint32> tryCountSampleIntervals( float32 sampleSpan ) { return test::ReflectedMethod<optional<uint32>( float32 )>::callStatic<ModelImportAnimation>( kTryCountSampleIntervals, sampleSpan ); }
        static bool             readChannel( const cgltf_animation_sampler& sampler, uint32 componentCount, ModelImportAnimation::ChannelData& outChannel ) { return test::ReflectedMethod<bool( const cgltf_animation_sampler&, uint32, ModelImportAnimation::ChannelData& )>::callStatic<ModelImportAnimation>( kReadChannel, sampler, componentCount, outChannel ); }
    };

    /** @brief 실수 배열 하나를 가리키는 glTF 접근자입니다. 칸끼리 주소로 이어지므로 `bindFloats` 로 자리에서 묶고 옮기지 않는다. */
    struct FloatAccessor
    {
        vector<float32>   _listValue;
        cgltf_buffer      _buffer{};
        cgltf_buffer_view _view{};
        cgltf_accessor    _accessor{};
    };

    /** @brief @p inoutAccessor 의 값 목록을 원소당 @p componentCount 개(@p type)인 접근자로 묶습니다. */
    void bindFloats( FloatAccessor& inoutAccessor, cgltf_type type, cgltf_size componentCount )
    {
        const cgltf_size byteCount              = inoutAccessor._listValue.size() * sizeof( float32 );
        inoutAccessor._buffer.data              = inoutAccessor._listValue.data();
        inoutAccessor._buffer.size              = byteCount;
        inoutAccessor._view.buffer              = &inoutAccessor._buffer;
        inoutAccessor._view.size                = byteCount;
        inoutAccessor._accessor.component_type  = cgltf_component_type_r_32f;
        inoutAccessor._accessor.type            = type;
        inoutAccessor._accessor.count           = inoutAccessor._listValue.size() / componentCount;
        inoutAccessor._accessor.stride          = sizeof( float32 ) * componentCount;
        inoutAccessor._accessor.buffer_view     = &inoutAccessor._view;
    }

    /** @brief 키 시각 @p listTime 과 이동 값(키마다 0 벡터)으로 선형 채널 하나를 읽은 결과입니다. */
    bool readTranslation( vector<float32> listTime )
    {
        FloatAccessor input;
        input._listValue = std::move( listTime );
        bindFloats( input, cgltf_type_scalar, 1 );
        FloatAccessor output;
        output._listValue.assign( input._listValue.size() * 3, 0.0f );
        bindFloats( output, cgltf_type_vec3, 3 );
        cgltf_animation_sampler sampler{};
        sampler.input         = &input._accessor;
        sampler.output        = &output._accessor;
        sampler.interpolation = cgltf_interpolation_type_linear;
        ModelImportAnimation::ChannelData channel;
        return ModelImportAnimationTestAccess::readChannel( sampler, 3, channel );
    }

    /** @brief 타깃 둘인 메시의 모프 가중치 채널 하나(키 시각 {0, @p lastTime}, 보간 @p interpolation)를 @p listWeight 로 읽습니다. */
    bool readMorphWeights( vector<float32> listWeight, vector<AnimationClipCurve>& outListCurve, cgltf_interpolation_type interpolation = cgltf_interpolation_type_linear,
                           float32 lastTime = 1.0f )
    {
        FloatAccessor input;
        input._listValue = vector<float32>{ 0.0f, lastTime };
        bindFloats( input, cgltf_type_scalar, 1 );
        FloatAccessor output;
        output._listValue = std::move( listWeight );
        bindFloats( output, cgltf_type_scalar, 1 );

        cgltf_primitive primitive{};
        primitive.targets_count = 2;
        cgltf_mesh mesh{};
        mesh.primitives       = &primitive;
        mesh.primitives_count = 1;
        cgltf_node node{};
        node.mesh = &mesh;
        cgltf_animation_sampler sampler{};
        sampler.input         = &input._accessor;
        sampler.output        = &output._accessor;
        sampler.interpolation = interpolation;
        cgltf_animation_channel channel{};
        channel.sampler     = &sampler;
        channel.target_node = &node;
        channel.target_path = cgltf_animation_path_type_weights;
        cgltf_animation animation{};
        animation.channels       = &channel;
        animation.channels_count = 1;
        animation.samplers       = &sampler;
        animation.samplers_count = 1;
        float32 duration = 0.0f;
        return ModelImportAnimation::readMorphWeightCurves( animation, 30.0f, outListCurve, duration );
    }

    /** @brief 본 하나의 계단(STEP) 이동 채널(키 시각 {0, @p lastTime}, X 값 0 → 1)을 30 Hz 로 다시 뽑고 마지막 표본의 X 크기를 반환합니다. 읽지 못하면 -1 입니다. */
    float32 resampleStepEnd( float32 lastTime )
    {
        FloatAccessor input;
        input._listValue = vector<float32>{ 0.0f, lastTime };
        bindFloats( input, cgltf_type_scalar, 1 );
        FloatAccessor output;
        output._listValue = vector<float32>{ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
        bindFloats( output, cgltf_type_vec3, 3 );

        cgltf_node              node{};
        cgltf_animation_sampler sampler{};
        sampler.input         = &input._accessor;
        sampler.output        = &output._accessor;
        sampler.interpolation = cgltf_interpolation_type_step;
        cgltf_animation_channel channel{};
        channel.sampler     = &sampler;
        channel.target_node = &node;
        channel.target_path = cgltf_animation_path_type_translation;
        cgltf_animation animation{};
        animation.channels       = &channel;
        animation.channels_count = 1;
        animation.samplers       = &sampler;
        animation.samplers_count = 1;

        Skeleton skeleton;
        if ( skeleton.addBone( hashed_string( "root" ), -1, BoneTransform{} ).has_value() == false )
            return -1.0f;
        unordered_map<const cgltf_node*, int32> mapJointBone;
        mapJointBone.emplace( &node, 0 );
        AnimationRawClip rawClip;
        const bool       bRead = ModelImportAnimation::resampleAnimation( animation, skeleton, mapJointBone, vector<BoneTransform>( 1 ), vector<float4x4>{ float4x4::Identity }, 30.0f, Duration{}, rawClip );
        return bRead ? MathUtil::abs( rawClip.getSample( rawClip._sampleCount - 1, 0 )._translation._x ) : -1.0f; // 엔진 공간으로 옮기며 부호가 바뀔 수 있다
    }

    constexpr uint32  kKeyCount = 61;
    constexpr float32 kLastKeyTime = 2.0f;

    /** @brief 키 @p keyIndex 의 시각입니다(같은 간격). */
    float32 makeKeyTime( uint32 keyIndex )
    {
        return kLastKeyTime * static_cast<float32>( keyIndex ) / static_cast<float32>( kKeyCount - 1 );
    }

    /** @brief 한 바퀴 사인(진폭 1)을 같은 간격 키로 구운 곡선입니다 — 임포트가 표본마다 키를 낸 모프 가중치 곡선의 모양이다. */
    AnimationClipCurve makeSineCurve()
    {
        AnimationClipCurve curve{};
        for ( uint32 keyIndex = 0; keyIndex < kKeyCount; ++keyIndex )
        {
            const float32 time = makeKeyTime( keyIndex );
            curve._listKey.push_back( AnimationClipCurve::Key{ time, MathUtil::sin( time * MathUtil::kPi ) } );
        }
        return curve;
    }

    /** @brief 형식이 틀린 클립 곁 데이터 하나와 그때 남는 로그 id 입니다. */
    struct MalformedClipData
    {
        const utf8* _pTestName;
        const utf8* _pText;
        const utf8* _pLogID;
    };

    constexpr MalformedClipData kArrMalformedClipData[] = {
        {     "NotifiesNotArray",                         R"({ "clips": { "walk": { "notifies": { "name": "step" } } } })",    "JSONFields.ValueUnreadable"},
        {     "NotifyNeedsTime",                         R"({ "clips": { "walk": { "notifies": [ { "name": "step" } ] } } })",    "JSONFields.RequiredFieldMissing"},
        {     "CurvesNotObject",                                     R"({ "clips": { "walk": { "curves": [ [ 0, 1 ] ] } } })",  "JSONFields.ValueUnreadable"},
        {     "CurveNotObject",                                     R"({ "clips": { "walk": { "curves": { "foot": 1 } } } })",          "JSONFields.ExpectedObject"},
        {     "LoopModePingPong",                                     R"({ "clips": { "walk": { "loopMode": "PingPong" } } })",          "ModelImporter.ClipDataLoopModeNot"},
        {     "UnknownClipKey",                                     R"({ "clips": { "walk": { "notify": [] } } })",          "JSONFields.UnknownField"},
        {"CurveTimeNotIncreasing", R"({ "clips": { "walk": { "curves": { "foot": { "keys": [ { "time": 0.5, "value": 1 }, { "time": 0.25, "value": 0 } ] } } } } })",       "ModelImporter.ClipDataCurveKeyTime"},
    };
} // namespace

/**
 * @brief [ModelImportAnimationTest] 키 시각이 유한하지 않거나 상한을 넘거나 순증가하지 않으면 채널 읽기가 실패하는지 검증
 * @details NaN 시각은 리샘플의 정수 변환 단언에, 큰 시각은 표본 수만큼의 거대한 할당에 닿는다. 순서가 틀리면 키 찾기(이분 탐색)가 엉뚱한 구간을 고른다.
 */
SW_TEST_CASE( ModelImportAnimationTest, ChannelRejectsInvalidKeyTimes )
{
    SW_EXPECT_TRUE( readTranslation( vector<float32>{ 0.0f, 0.5f, 1.0f } ) );
    SW_EXPECT_LOG( "ModelImporter.AnimationKeyTimeInvalid" );
    SW_EXPECT_FALSE( readTranslation( vector<float32>{ 0.0f, std::numeric_limits<float32>::quiet_NaN() } ) );
    SW_EXPECT_FALSE( readTranslation( vector<float32>{ 0.0f, ModelImportAnimation::kMaxKeyTime.toSecondsFloat32() * 2.0f } ) );
    SW_EXPECT_FALSE( readTranslation( vector<float32>{ 0.5f, 0.5f } ) );
    SW_EXPECT_FALSE( readTranslation( vector<float32>{ -1.0f, 0.0f } ) );
}

/**
 * @brief [ModelImportAnimationTest] 표본 구간 수가 유한하지 않거나 상한을 넘으면 빈 값이고, 그 밖은 올림한 수(1 이상)인지 검증
 */
SW_TEST_CASE( ModelImportAnimationTest, SampleIntervalsAreBounded )
{
    SW_EXPECT_FALSE( ModelImportAnimationTestAccess::tryCountSampleIntervals( std::numeric_limits<float32>::quiet_NaN() ).has_value() );
    SW_EXPECT_FALSE( ModelImportAnimationTestAccess::tryCountSampleIntervals( std::numeric_limits<float32>::infinity() ).has_value() );
    SW_EXPECT_FALSE( ModelImportAnimationTestAccess::tryCountSampleIntervals( static_cast<float32>( ModelImportAnimation::kMaxSampleIntervalCount ) * 2.0f ).has_value() );
    const optional<uint32> rounded = ModelImportAnimationTestAccess::tryCountSampleIntervals( 2.5f );
    SW_REQUIRE_TRUE( rounded.has_value() );
    SW_EXPECT_EQUAL( 3u, *rounded );
    const optional<uint32> atLeastOne = ModelImportAnimationTestAccess::tryCountSampleIntervals( 0.0f );
    SW_REQUIRE_TRUE( atLeastOne.has_value() );
    SW_EXPECT_EQUAL( 1u, *atLeastOne );
}

/**
 * @brief [ModelImportAnimationTest] 모프 가중치 채널이 타깃마다 키 시각의 값을 담은 곡선이 되고, 값이 키 수 × 타깃 수에 모자라면 읽기가 실패하는지 검증
 * @details 값이 모자랄 때 평가 실패를 건너뛰면 키 없는 곡선이 말없이 남는다.
 */
SW_TEST_CASE( ModelImportAnimationTest, MorphWeightCurvesFollowTheKeys )
{
    vector<AnimationClipCurve> listCurve;
    SW_REQUIRE_TRUE( readMorphWeights( vector<float32>{ 0.0f, 1.0f, 0.5f, 0.25f }, listCurve ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listCurve.size() );
    SW_EXPECT_TRUE( listCurve[1]._name == hashed_string( "target1" ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listCurve[1]._listKey.size() );
    SW_EXPECT_NEAR( 1.0f, listCurve[1]._listKey[0]._value, 1e-6f );
    SW_EXPECT_NEAR( 1.0f, listCurve[1]._listKey[1]._time, 1e-6f );
    SW_EXPECT_NEAR( 0.25f, listCurve[1]._listKey[1]._value, 1e-6f );

    SW_EXPECT_LOG( "ModelImporter.MorphWeightValuesShort" );
    SW_EXPECT_FALSE( readMorphWeights( vector<float32>{ 0.0f, 1.0f }, listCurve ) );
}

/**
 * @brief [ModelImportAnimationTest] 계단(STEP) 모프 가중치 채널은 다음 키까지 값을 지키는 곡선이 되는지 검증
 * @details 결함: 키 시각의 값만 실어 런타임 곡선이 키 사이를 선형으로 이었다(1 → 0.25 의 가운데가 0.625). 값이 바뀌기 바로 앞에 앞 값을 한 번 더 적어 계단을 만든다.
 *          값이 그대로인 타깃은 키를 더하지 않는다. 끝 키 시각에서는 새 값이다 — 앞 값을 같은 시각에 적으면 끝에서 멈추는 재생(`LoopMode::Once`)이 마지막 값을 내지 못한다.
 *          float32 간격이 0.1 ms 보다 넓은 긴 클립(3000 초)에서도 같다.
 */
SW_TEST_CASE( ModelImportAnimationTest, StepMorphWeightCurvesHoldUntilTheNextKey )
{
    vector<AnimationClipCurve> listCurve;
    SW_REQUIRE_TRUE( readMorphWeights( vector<float32>{ 0.0f, 1.0f, 0.0f, 0.25f }, listCurve, cgltf_interpolation_type_step ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listCurve.size() );
    SW_EXPECT_EQUAL( size_t{ 2 }, listCurve[0]._listKey.size() ); // 0 → 0: 바뀌지 않았다
    SW_REQUIRE_EQUAL( size_t{ 3 }, listCurve[1]._listKey.size() );
    SW_EXPECT_NEAR( 1.0f, listCurve[1].evaluate( 0.5f ), 1e-6f );
    SW_EXPECT_NEAR( 1.0f, listCurve[1].evaluate( 0.99f ), 1e-6f );
    SW_EXPECT_NEAR( 0.25f, listCurve[1].evaluate( 2.0f ), 1e-6f ); // 마지막 키 뒤는 새 값이다
    SW_EXPECT_NEAR( 0.25f, listCurve[1]._listKey[2]._value, 1e-6f );
    SW_EXPECT_NEAR( 0.25f, listCurve[1].evaluate( 1.0f ), 1e-6f ); // `Once` 재생이 멈추는 시각

    constexpr float32 kLongTime = 3000.0f;
    SW_REQUIRE_TRUE( readMorphWeights( vector<float32>{ 0.0f, 1.0f, 0.0f, 0.25f }, listCurve, cgltf_interpolation_type_step, kLongTime ) );
    SW_EXPECT_NEAR( 0.25f, listCurve[1].evaluate( kLongTime ), 1e-6f );
    SW_EXPECT_NEAR( 1.0f, listCurve[1].evaluate( kLongTime - 0.01f ), 1e-6f );
}

/**
 * @brief [ModelImportAnimationTest] 관절 계단(STEP) 채널을 다시 뽑은 마지막 표본이 마지막 키의 값인지 검증
 * @details 결함: 마지막 표본의 시각을 길이 × 번호 / 구간 수로 구해, 길이에 따라 1 ulp 짧아져(30 Hz 25 구간 = 25 / 30 초) 앞 키의 값을 뽑았다.
 */
SW_TEST_CASE( ModelImportAnimationTest, ResampledStepChannelEndsOnTheLastKey )
{
    for ( uint32 frameCount = 1; frameCount <= 60; ++frameCount )
    {
        SW_EXPECT_NEAR( 1.0f, resampleStepEnd( static_cast<float32>( frameCount ) / 30.0f ), 1e-6f );
    }
}

/**
 * @brief [ModelImportAnimationTest] 한 직선 위의 키는 양 끝만 남고, 굽은 곡선은 키가 줄되 원래 키 시각과 그 사이에서 허용 오차를 넘지 않는다
 */
SW_TEST_CASE( ModelImportAnimationTest, ReduceCurveKeysStaysWithinTheTolerance )
{
    AnimationClipCurve line{};
    for ( uint32 keyIndex = 0; keyIndex < kKeyCount; ++keyIndex )
    {
        line._listKey.push_back( AnimationClipCurve::Key{ makeKeyTime( keyIndex ), makeKeyTime( keyIndex ) } ); // 기울기가 있어야 보간을 본다
    }
    SW_EXPECT_EQUAL( kKeyCount - 2u, ModelImportAnimation::reduceCurveKeys( line, 1.0e-6f ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, line._listKey.size() );
    SW_EXPECT_NEAR( 0.0f, line._listKey[0]._time, 0.0f );
    SW_EXPECT_NEAR( kLastKeyTime, line._listKey[1]._time, 0.0f );

    constexpr float32        kTolerance = 0.01f;
    const AnimationClipCurve original   = makeSineCurve();
    AnimationClipCurve       reduced    = original;
    const uint32             removed    = ModelImportAnimation::reduceCurveKeys( reduced, kTolerance );
    SW_EXPECT_TRUE( removed > 0u );
    SW_EXPECT_EQUAL( original._listKey.size(), reduced._listKey.size() + removed );
    SW_EXPECT_TRUE( reduced._listKey.size() >= 5u ); // 사인 한 바퀴는 양 끝 · 두 꼭대기 · 가운데 없이는 0.01 안에 들 수 없다
    // 두 곡선 모두 키 사이가 선형이라 차이는 원래 키 시각에서 가장 크다. 키 사이 가운데도 함께 본다.
    for ( uint32 probeIndex = 0; probeIndex < ( kKeyCount - 1 ) * 2 + 1; ++probeIndex )
    {
        const float32 time = kLastKeyTime * static_cast<float32>( probeIndex ) / static_cast<float32>( ( kKeyCount - 1 ) * 2 );
        SW_EXPECT_NEAR( original.evaluate( time ), reduced.evaluate( time ), kTolerance + 1.0e-5f );
    }

    // 허용 오차가 진폭보다 크면 양 끝만 남는다.
    AnimationClipCurve flat = original;
    ModelImportAnimation::reduceCurveKeys( flat, 2.0f );
    SW_EXPECT_EQUAL( size_t{ 2 }, flat._listKey.size() );
}

/**
 * @brief [ModelImportAnimationTest] 시각이 같은 키(계단)와 키가 둘 이하인 곡선은 키 줄이기 뒤에도 그대로다
 */
SW_TEST_CASE( ModelImportAnimationTest, ReduceCurveKeysKeepsStepsAndShortCurves )
{
    AnimationClipCurve step{};
    step._listKey = vector<AnimationClipCurve::Key>{
        {0.0f, 0.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
        {2.0f, 1.0f}
    };
    SW_EXPECT_EQUAL( 0u, ModelImportAnimation::reduceCurveKeys( step, 0.1f ) );
    SW_EXPECT_EQUAL( size_t{ 4 }, step._listKey.size() );
    SW_EXPECT_NEAR( 0.0f, step.evaluate( 0.75f ), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, step.evaluate( 1.25f ), 1.0e-6f );

    AnimationClipCurve pair{};
    pair._listKey = vector<AnimationClipCurve::Key>{
        {0.0f, 0.0f},
        {1.0f, 1.0f}
    };
    SW_EXPECT_EQUAL( 0u, ModelImportAnimation::reduceCurveKeys( pair, 10.0f ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, pair._listKey.size() );
}

/**
 * @brief [ModelImportAnimationTest] 클립 곁 데이터의 형식이 틀린 칸(배열이 아닌 notifies · 객체가 아닌 curves · 객체가 아닌 곡선 · 빠진 알림 시각 · 모르는 키 · 순증가하지 않는 곡선 시각)과 왕복 반복이 읽기 오류인지 검증
 * @details 조용히 건너뛰면 적은 알림 · 곡선이 임포트 결과에서 말없이 빠진다.
 */
SW_TEST_CASE_EACH( ModelImportAnimationTest, MalformedClipDataIsAnError, kArrMalformedClipData )
{
    const AbsolutePath sourcePath = test::TestRunner::makeScratchPath( "ModelImportClipData" ).join( "hero.glb" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( ModelImporter::makeClipDataPath( sourcePath ), string_view{ param._pText } ).has_value() );
    unordered_map<string, ClipTrackContent> mapExtra;
    SW_EXPECT_LOG( param._pLogID );
    SW_EXPECT_FALSE( ModelImportAnimation::readClipData( sourcePath, mapExtra ) );
    SW_EXPECT_TRUE( FileUtil::removeFolder( sourcePath.getParent() ).has_value() );
}

/**
 * @brief [ModelImportAnimationTest] 형식이 맞는 클립 곁 데이터는 반복 · 알림 · 곡선 키가 적은 값 그대로 읽히는지 검증
 */
SW_TEST_CASE( ModelImportAnimationTest, ClipDataIsRead )
{
    const AbsolutePath sourcePath = test::TestRunner::makeScratchPath( "ModelImportClipDataValid" ).join( "hero.glb" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( ModelImporter::makeClipDataPath( sourcePath ), string_view{ R"({ "clips": { "walk": {
        "loopMode": "Loop",
        "notifies": [ { "name": "Swing", "time": 0.2, "duration": 0.25 }, { "name": "Impact", "time": 0.5 } ],
        "curves": { "foot": { "keys": [ { "time": 0, "value": 1 }, { "time": 0.5, "value": 0.25 } ] } }
    } } })" } )
                         .has_value() );
    unordered_map<string, ClipTrackContent> mapExtra;
    SW_REQUIRE_TRUE( ModelImportAnimation::readClipData( sourcePath, mapExtra ) );
    const auto it = mapExtra.find( string( "walk" ) );
    SW_REQUIRE_TRUE( it != mapExtra.end() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, it->second._listCurve.size() );
    SW_EXPECT_TRUE( it->second._listCurve[0]._name == hashed_string( "foot" ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, it->second._listCurve[0]._listKey.size() );
    SW_EXPECT_NEAR( 0.5f, it->second._listCurve[0]._listKey[1]._time, 1e-6f );
    SW_EXPECT_NEAR( 0.25f, it->second._listCurve[0]._listKey[1]._value, 1e-6f );
    SW_EXPECT_TRUE( it->second._loopMode == LoopMode::Loop );
    SW_REQUIRE_EQUAL( size_t{ 2 }, it->second._listNotify.size() );
    SW_EXPECT_TRUE( it->second._listNotify[0]._name == hashed_string( "Swing" ) );
    SW_EXPECT_NEAR( 0.2f, it->second._listNotify[0]._time, 1e-6f );
    SW_EXPECT_NEAR( 0.25f, it->second._listNotify[0]._duration.toSecondsFloat32(), 1e-6f );
    SW_EXPECT_TRUE( FileUtil::removeFolder( sourcePath.getParent() ).has_value() );
}

/** @brief [ModelImportAnimationTest] 클립 데이터(`.clips.json`)의 알림 · 곡선은 읽고 쓰고 다시 읽어도 키 · 값이 같다 */
SW_TEST_CASE( ModelImportAnimationTest, ClipDataSurvivesRewrite )
{
    FormatRoundTripTestUtil::expectJSONSurvivesRewrite( "sw::editor::ModelClipDataFile",
                                                        R"({ "clips": { "run": { "loopMode": "Loop", "notifies": [ { "name": "step", "time": 0.5, "duration": 0.25 } ],)"
                                                        R"( "curves": { "speed": { "keys": [ { "time": 0.5, "value": 1.5 }, { "time": 0.75, "value": -2.5 } ] } } } } })" );
}

SW_TEST_FILE_END()
