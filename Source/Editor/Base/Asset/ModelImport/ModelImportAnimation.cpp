/**
 * @file ModelImportAnimation.cpp
 * @brief 모델 임포트의 스켈레톤 · 애니메이션 채널 읽기 · 리샘플 · 모프 가중치 곡선 · 클립 곁 데이터(`.clips.json`) 읽기와 쓰기입니다.
 */
#include "pch.h"

#include "Editor/Base/Asset/ModelImport/ModelImportAnimation.h"

#include "Core/Container/map.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/ModelImport/ModelImportUtil.h"
#include "Editor/Base/Asset/ModelImport/ModelImporter.h"

#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <algorithm>

namespace sw::editor
{
    /** @brief 한 관절의 이동, 회전, 스케일 채널입니다. 채널이 없으면 비어 있습니다. */
    struct ModelImportAnimation::JointChannels
    {
        ChannelData _translation;
        ChannelData _rotation;
        ChannelData _scale;
    };

    /** @brief 클립 부가 데이터의 알림 하나입니다. 이름과 시각이 필수라 `AnimationNotifyEvent`(스프라이트 클립은 같은 칸을 생략할 수 있다)와 따로 둔다. */
    REFLECT()
    struct ModelClipDataNotify
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY( Required, Units = s )
        float32 _time{ 0.0f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _duration{};
    };

    /** @brief 클립 부가 데이터의 곡선 키 하나입니다. */
    REFLECT()
    struct ModelClipDataCurveKey
    {
        REFLECT_BODY();

        PROPERTY( Required, Units = s )
        float32 _time{ 0.0f };
        PROPERTY( Required )
        float32 _value{ 0.0f };
    };

    /** @brief 클립 부가 데이터의 곡선 하나입니다. */
    REFLECT()
    struct ModelClipDataCurve
    {
        REFLECT_BODY();

        PROPERTY( Name = "keys", Required )
        vector<ModelClipDataCurveKey> _listKey{};
    };

    /** @brief 클립 부가 데이터의 클립 하나입니다. */
    REFLECT()
    struct ModelClipDataClip
    {
        REFLECT_BODY();

        PROPERTY()
        optional<LoopMode> _loopMode{};
        PROPERTY( Name = "notifies" )
        vector<ModelClipDataNotify> _listNotify{};
        PROPERTY( Name = "curves" )
        map<string, ModelClipDataCurve> _mapCurve{}; ///< 키는 곡선 이름
    };

    /** @brief 클립 부가 데이터 파일(`<y>.clips.json`)의 뿌리입니다. */
    REFLECT()
    struct ModelClipDataFile
    {
        REFLECT_BODY();

        PROPERTY( Name = "clips", Required )
        map<string, ModelClipDataClip> _mapClip{}; ///< 키는 클립 이름
    };

    namespace
    {
        struct ModelImportAnimationInternal
        {
            static constexpr float32 kHermiteSquareWeight = 3.0f; ///< 에르미트 기저 2t³ − 3t² + 1 과 −2t³ + 3t² 의 t² 계수

            /** @brief 곡선 키 줄이기가 보는 구간입니다(양 끝 키 번호, 양 끝은 남는 키다). */
            struct KeySpan
            {
                size_t _first{ 0 };
                size_t _last{ 0 };
            };

            /** @brief 입력 접근자 @p pInput 을 키 시각으로 읽고 `isValidNextKeyTime` 으로 순서를 봅니다. 관절 채널과 모프 가중치 채널이 함께 쓴다. */
            [[nodiscard]] static bool readKeyTimes( const cgltf_accessor* pInput, vector<float32>& outListTime )
            {
                if ( ModelImportUtil::unpackFloats( pInput, 1, outListTime ) == false )
                    return false;
                for ( size_t keyIndex = 0; keyIndex < outListTime.size(); ++keyIndex )
                {
                    const float32* pPrevious = keyIndex > 0 ? &outListTime[keyIndex - 1] : nullptr;
                    if ( ModelImportAnimation::isValidNextKeyTime( pPrevious, outListTime[keyIndex] ) == false )
                    {
                        SW_LOG_ERROR_ID( "ModelImporter.AnimationKeyTimeInvalid", "glTF 애니메이션 키 %# 의 시각 %# 은 유한하고 0 이상 %# 초 이하이며 앞 키보다 커야 합니다", static_cast<uint32>( keyIndex ),
                                         outListTime[keyIndex], ModelImportAnimation::kMaxKeyTime.toSecondsFloat32() );
                        outListTime.clear();
                        return false;
                    }
                }
                return true;
            }

            /** @brief 0 초부터 끝 시각 @p lastTime 까지를 @p intervalCount 구간으로 나눈 표본 @p sampleIndex 의 시각입니다. 마지막 표본은 끝 시각 그대로다 — 곱하고 나누면 1 ulp 짧아질 수 있고, 그러면 계단 채널이 마지막 키의 값을 놓친다. */
            static float32 computeSampleTime( float32 lastTime, uint32 sampleIndex, uint32 intervalCount )
            {
                return sampleIndex >= intervalCount ? lastTime : lastTime * static_cast<float32>( sampleIndex ) / static_cast<float32>( intervalCount );
            }

            /** @brief 계단 곡선에서 새 값 키 @p time 바로 앞에 앞 값을 붙들어 두는 키의 시각입니다. 간격은 0.1 ms 이고, 긴 클립에서는 float32 간격보다 넓게 시각의 백만분의 일이다. */
            static float32 computeStepHoldTime( float32 time )
            {
                return time - MathUtil::max( MathUtil::kLooseEpsilon, time * MathUtil::kEpsilon );
            }

            /**
             * @brief 채널을 @p time 에서 평가해 값을 구합니다. glTF 보간을 따르며, LINEAR 는 회전이면 slerp, STEP 은 계단, CUBICSPLINE 은 에르미트입니다. 키가 없으면 false 입니다.
             * @details CUBICSPLINE 의 출력은 키마다 (들어오는 접선, 값, 나가는 접선) 셋이다. 접선에 키 간격을 곱해 에르미트 기저로 섞는다.
             */
            static bool evaluateChannel( const ModelImportAnimation::ChannelData& channel, float32 time, bool bRotation, float32* pOutValue )
            {
                const size_t keyCount = channel._listTime.size();
                const uint32 width    = channel._componentCount;
                if ( keyCount == 0 || width == 0 )
                    return false;
                const bool   bCubic      = channel._interpolation == cgltf_interpolation_type_cubic_spline;
                const size_t valueStride = bCubic ? width * 3u : width;
                const size_t valueOffset = bCubic ? width : 0u;
                if ( channel._listValue.size() < keyCount * valueStride )
                    return false;

                // 키 시각은 순증가다(glTF 명세) — 표본마다 앞에서부터 훑으면 긴 클립의 비용이 표본 수 × 키 수다.
                const size_t nextKey = static_cast<size_t>( std::upper_bound( channel._listTime.begin(), channel._listTime.end(), time ) - channel._listTime.begin() );
                if ( nextKey == 0 || nextKey == keyCount )
                {
                    const size_t key = nextKey == 0 ? 0 : keyCount - 1;
                    Memory::copy( pOutValue, &channel._listValue[key * valueStride + valueOffset], width * sizeof( float32 ) );
                    return true;
                }
                const size_t   previousKey = nextKey - 1;
                const float32  span        = channel._listTime[nextKey] - channel._listTime[previousKey];
                const float32  alpha       = span > 0.0f ? ( time - channel._listTime[previousKey] ) / span : 0.0f;
                const float32* pFrom       = &channel._listValue[previousKey * valueStride + valueOffset];
                const float32* pTo         = &channel._listValue[nextKey * valueStride + valueOffset];
                if ( channel._interpolation == cgltf_interpolation_type_step )
                {
                    Memory::copy( pOutValue, pFrom, width * sizeof( float32 ) );
                    return true;
                }
                if ( bCubic )
                {
                    const float32* pOutTangent = &channel._listValue[static_cast<size_t>( previousKey ) * valueStride + static_cast<size_t>( width ) * 2u];
                    const float32* pInTangent  = &channel._listValue[static_cast<size_t>( nextKey ) * valueStride];
                    const float32  alpha2      = alpha * alpha;
                    const float32  alpha3      = alpha2 * alpha;
                    for ( uint32 component = 0; component < width; ++component )
                    {
                        pOutValue[component] = ( 2.0f * alpha3 - ModelImportAnimationInternal::kHermiteSquareWeight * alpha2 + 1.0f ) * pFrom[component] + ( alpha3 - 2.0f * alpha2 + alpha ) * span * pOutTangent[component] +
                                               ( -2.0f * alpha3 + ModelImportAnimationInternal::kHermiteSquareWeight * alpha2 ) * pTo[component] + ( alpha3 - alpha2 ) * span * pInTangent[component];
                    }
                }
                else if ( bRotation )
                {
                    const quaternion rotation = quaternion::slerp( quaternion{ pFrom }, quaternion{ pTo }, alpha );
                    pOutValue[0]              = rotation._x;
                    pOutValue[1]              = rotation._y;
                    pOutValue[2]              = rotation._z;
                    pOutValue[3]              = rotation._w;
                }
                else
                {
                    for ( uint32 component = 0; component < width; ++component )
                    {
                        pOutValue[component] = MathUtil::lerp( pFrom[component], pTo[component], alpha );
                    }
                }
                return true;
            }

            /** @brief 관절 하나를 @p time 에서 샘플링합니다(glTF 공간). 채널이 없는 성분은 노드의 레스트 값을 씁니다. */
            static BoneTransform sampleJoint( const ModelImportAnimation::JointChannels& channels, const BoneTransform& rest, float32 time )
            {
                BoneTransform sample = rest;
                float32       arrValue[4]{};
                if ( evaluateChannel( channels._translation, time, false, arrValue ) )
                    sample._translation = float3{ arrValue };
                if ( evaluateChannel( channels._rotation, time, true, arrValue ) )
                    sample._rotation = quaternion{ arrValue }.normalized();
                if ( evaluateChannel( channels._scale, time, false, arrValue ) )
                    sample._scale = float3{ arrValue };
                return sample;
            }

            /** @brief 채널의 마지막 키 시각을 반환합니다. */
            static float32 findLastTime( const ModelImportAnimation::ChannelData& channel )
            {
                return channel._listTime.empty() ? 0.0f : channel._listTime.back();
            }
        };
    } // namespace

    BoneTransform ModelImportAnimation::readNodeLocal( const cgltf_node& node )
    {
        BoneTransform transform{};
        if ( node.has_matrix != 0 )
        {
            float32 arrMatrix[ModelImportUtil::kMatrixFloatCount]{};
            Memory::copy( arrMatrix, node.matrix, sizeof( arrMatrix ) );
            transform = BoneTransform::makeFromMatrix( float4x4{ arrMatrix } );
            return transform;
        }
        if ( node.has_translation != 0 )
            transform._translation = float3{ node.translation[0], node.translation[1], node.translation[2] };
        if ( node.has_rotation != 0 )
            transform._rotation = quaternion{ node.rotation[0], node.rotation[1], node.rotation[2], node.rotation[3] }.normalized();
        if ( node.has_scale != 0 )
            transform._scale = float3{ node.scale[0], node.scale[1], node.scale[2] };
        return transform;
    }

    bool ModelImportAnimation::isValidNextKeyTime( const float32* pPrevious, float32 time )
    {
        const bool bInRange = MathUtil::isFinite( time ) && 0.0f <= time && time <= kMaxKeyTime.toSecondsFloat32();
        return bInRange && ( pPrevious == nullptr || *pPrevious < time );
    }

    optional<uint32> ModelImportAnimation::tryCountSampleIntervals( float32 sampleSpan )
    {
        if ( MathUtil::isFinite( sampleSpan ) == false || sampleSpan > static_cast<float32>( kMaxSampleIntervalCount ) )
            return {};
        return MathUtil::max( 1u, MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( sampleSpan ) ) );
    }

    bool ModelImportAnimation::readChannel( const cgltf_animation_sampler& sampler, uint32 componentCount, ChannelData& outChannel )
    {
        outChannel                 = ChannelData{};
        outChannel._componentCount = componentCount;
        outChannel._interpolation  = sampler.interpolation;
        if ( sampler.input == nullptr || sampler.output == nullptr )
            return true; // 샘플러가 가리키는 접근자가 없는 채널은 키가 없다(레스트 값을 쓴다)
        // 접근자 하나를 통째로 읽는다 — 키 하나씩 읽다 실패한 키를 0 으로 남기지 않는다.
        return ModelImportAnimationInternal::readKeyTimes( sampler.input, outChannel._listTime ) && ModelImportUtil::unpackFloats( sampler.output, componentCount, outChannel._listValue );
    }

    bool ModelImportAnimation::resampleAnimation( const cgltf_animation& animation, const Skeleton& skeleton, const unordered_map<const cgltf_node*, int32>& mapJointBone,
                                                  const vector<BoneTransform>& listRest, const vector<float4x4>& listParentOffset, float32 sampleRate, Duration minimumDuration,
                                                  AnimationRawClip& outRawClip )
    {
        const uint32          boneCount = skeleton.getBoneCount();
        vector<JointChannels> listChannel( boneCount );
        float32               duration = minimumDuration.toSecondsFloat32();
        for ( cgltf_size channelIndex = 0; channelIndex < animation.channels_count; ++channelIndex )
        {
            const cgltf_animation_channel& channel = animation.channels[channelIndex];
            const auto                     it      = channel.target_node != nullptr ? mapJointBone.find( channel.target_node ) : mapJointBone.end();
            if ( it == mapJointBone.end() || channel.sampler == nullptr )
                continue; // 관절이 아닌 노드 · 모프 가중치(커브로 따로 싣는다 — readMorphWeightCurves)
            JointChannels& joint = listChannel[static_cast<uint32>( it->second )];
            bool           bRead = true;
            if ( channel.target_path == cgltf_animation_path_type_translation )
                bRead = readChannel( *channel.sampler, 3, joint._translation );
            else if ( channel.target_path == cgltf_animation_path_type_rotation )
                bRead = readChannel( *channel.sampler, 4, joint._rotation );
            else if ( channel.target_path == cgltf_animation_path_type_scale )
                bRead = readChannel( *channel.sampler, 3, joint._scale );
            if ( bRead == false )
                return false;
        }
        for ( const JointChannels& joint : listChannel )
        {
            duration = MathUtil::max( duration, MathUtil::max( ModelImportAnimationInternal::findLastTime( joint._translation ), MathUtil::max( ModelImportAnimationInternal::findLastTime( joint._rotation ), ModelImportAnimationInternal::findLastTime( joint._scale ) ) ) );
        }

        uint32 intervalCount = 0;
        if ( duration > 0.0f )
        {
            const optional<uint32> counted = tryCountSampleIntervals( duration * sampleRate - MathUtil::kCoarseEpsilon );
            if ( counted.has_value() == false )
            {
                SW_LOG_ERROR_ID( "ModelImporter.AnimationTooManySamples", "애니메이션 '%#' 의 길이 %# 초 × 표본율 %# 이 표본 구간 상한 %# 을 넘습니다", animation.name != nullptr ? animation.name : "", duration,
                                 sampleRate, kMaxSampleIntervalCount );
                return false;
            }
            intervalCount = *counted;
        }
        outRawClip              = AnimationRawClip{};
        outRawClip._sampleCount = intervalCount + 1;
        outRawClip._sampleRate  = intervalCount > 0 ? static_cast<float32>( intervalCount ) / duration : sampleRate;
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            outRawClip._listTrackName.push_back( skeleton.getBone( boneIndex )._name );
            outRawClip._listTrackParent.push_back( skeleton.getBone( boneIndex )._parentIndex );
        }
        outRawClip._listSample.resize( static_cast<size_t>( outRawClip._sampleCount ) * boneCount );
        for ( uint32 sampleIndex = 0; sampleIndex < outRawClip._sampleCount; ++sampleIndex )
        {
            const float32 time = ModelImportAnimationInternal::computeSampleTime( duration, sampleIndex, intervalCount );
            for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
            {
                BoneTransform sample = ModelImportUtil::convertTransformToEngineSpace( ModelImportAnimationInternal::sampleJoint( listChannel[boneIndex], listRest[boneIndex], time ) );
                if ( listParentOffset[boneIndex] != float4x4::Identity )
                    sample = BoneTransform::makeFromMatrix( sample.toMatrix() * listParentOffset[boneIndex] );
                outRawClip._listSample[static_cast<size_t>( sampleIndex ) * boneCount + boneIndex] = sample;
            }
        }
        return true;
    }

    bool ModelImportAnimation::readMorphWeightCurves( const cgltf_animation& animation, float32 sampleRate, vector<AnimationClipCurve>& outListCurve, float32& outDuration )
    {
        outListCurve.clear();
        unordered_set<hashed_string> uniqueCurveName; // 이미 낸 곡선 이름 — 곡선마다 낸 목록을 훑지 않는다(모프 수의 제곱). 목록은 처음 나온 순서다
        float32&                     duration = outDuration;
        duration                              = 0.0f;
        for ( cgltf_size channelIndex = 0; channelIndex < animation.channels_count; ++channelIndex )
        {
            const cgltf_animation_channel& channel                = animation.channels[channelIndex];
            const bool                     bNotMorphWeightChannel = channel.target_path != cgltf_animation_path_type_weights || channel.sampler == nullptr || channel.target_node == nullptr ||
                                                                    channel.target_node->mesh == nullptr || channel.sampler->input == nullptr || channel.sampler->output == nullptr;
            if ( bNotMorphWeightChannel )
                continue;
            const cgltf_mesh& mesh        = *channel.target_node->mesh;
            const cgltf_size  targetCount = mesh.primitives_count > 0 ? mesh.primitives[0].targets_count : 0;
            if ( targetCount == 0 )
                continue;
            ChannelData data{};
            data._componentCount = static_cast<uint32>( targetCount );
            data._interpolation  = channel.sampler->interpolation;
            // 접근자 하나를 통째로 읽는다 — 키 하나씩 읽다 실패한 키를 0 으로 남기지 않는다.
            if ( ModelImportAnimationInternal::readKeyTimes( channel.sampler->input, data._listTime ) == false || ModelImportUtil::unpackFloats( channel.sampler->output, 1, data._listValue ) == false )
                return false;
            const float32 lastTime = ModelImportAnimationInternal::findLastTime( data );
            duration               = MathUtil::max( duration, lastTime );
            // 키 시각(선형 · 계단) 또는 표본율 격자(큐빅)에서 값을 뽑는다.
            vector<float32> listTime = data._listTime;
            if ( data._interpolation == cgltf_interpolation_type_cubic_spline && sampleRate > 0.0f )
            {
                listTime.clear();
                const optional<uint32> intervalCount = tryCountSampleIntervals( lastTime * sampleRate );
                if ( intervalCount.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.AnimationTooManySamples", "애니메이션 '%#' 의 모프 가중치 길이 %# 초 × 표본율 %# 이 표본 구간 상한 %# 을 넘습니다", animation.name != nullptr ? animation.name : "",
                                     lastTime, sampleRate, kMaxSampleIntervalCount );
                    return false;
                }
                for ( uint32 sampleIndex = 0; sampleIndex <= *intervalCount; ++sampleIndex )
                {
                    listTime.push_back( ModelImportAnimationInternal::computeSampleTime( lastTime, sampleIndex, *intervalCount ) );
                }
            }
            // 곡선을 낼 타깃(이름이 처음 나온 것)을 먼저 정하고 시각마다 채널을 한 번 평가해 곡선마다 나눠 넣는다. 타깃마다 평가하면 키 수 × 타깃 수 × 타깃 수다.
            const size_t   firstCurve = outListCurve.size();
            vector<uint32> listTarget;
            for ( cgltf_size targetIndex = 0; targetIndex < targetCount; ++targetIndex )
            {
                const hashed_string name = ModelImportUtil::makeMorphTargetName( &mesh, targetIndex );
                if ( uniqueCurveName.insert( name ).second == false )
                    continue;
                AnimationClipCurve curve{};
                curve._name = name;
                outListCurve.push_back( std::move( curve ) );
                listTarget.push_back( static_cast<uint32>( targetIndex ) );
            }
            if ( listTarget.empty() )
                continue;
            // 계단 채널은 다음 키까지 값을 지킨다. 런타임 곡선(`AnimationClipCurve::evaluate`)은 키 사이를 선형으로 잇기 때문에, 값이 바뀌기 바로 앞에 앞 값을 한 번 더 적어 계단을 만든다.
            // 같은 시각에 적으면 그 시각의 값이 앞 값이라, 끝 시각에 멈추는 재생(`LoopMode::Once`)이 마지막 값을 내지 못한다.
            const bool      bStep = data._interpolation == cgltf_interpolation_type_step;
            vector<float32> listValue( targetCount );
            for ( const float32 time : listTime )
            {
                // 값이 키 수만큼 없으면 평가가 실패한다. 건너뛰면 키 없는 곡선이 말없이 남는다.
                if ( ModelImportAnimationInternal::evaluateChannel( data, time, false, listValue.data() ) == false )
                {
                    SW_LOG_ERROR_ID( "ModelImporter.MorphWeightValuesShort", "애니메이션 '%#' 의 모프 가중치 값 %# 개가 키 %# 개 × 타깃 %# 개에 모자랍니다", animation.name != nullptr ? animation.name : "",
                                     static_cast<uint32>( data._listValue.size() ), static_cast<uint32>( data._listTime.size() ), static_cast<uint32>( targetCount ) );
                    return false;
                }
                for ( size_t curveIndex = 0; curveIndex < listTarget.size(); ++curveIndex )
                {
                    vector<AnimationClipCurve::Key>& listKey         = outListCurve[firstCurve + curveIndex]._listKey;
                    const float32                    value           = listValue[listTarget[curveIndex]];
                    const bool                       bStepToNewValue = bStep && listKey.empty() == false && listKey.back()._value != value;
                    if ( bStepToNewValue )
                        listKey.push_back( AnimationClipCurve::Key{ MathUtil::max( listKey.back()._time, ModelImportAnimationInternal::computeStepHoldTime( time ) ), listKey.back()._value } );
                    listKey.push_back( AnimationClipCurve::Key{ time, value } );
                }
            }
        }
        return true;
    }

    uint32 ModelImportAnimation::reduceCurveKeys( AnimationClipCurve& curve, float32 tolerance )
    {
        using Key     = AnimationClipCurve::Key;
        using KeySpan = ModelImportAnimationInternal::KeySpan;

        vector<Key>& listKey  = curve._listKey;
        const size_t keyCount = listKey.size();
        if ( keyCount < 3 )
            return 0;
        vector<uint8> listKept( keyCount, SW_FALSE );
        listKept.front() = SW_TRUE;
        listKept.back()  = SW_TRUE;
        vector<KeySpan> listSpan;
        listSpan.push_back( KeySpan{ 0, keyCount - 1 } );
        while ( listSpan.empty() == false )
        {
            const KeySpan span = listSpan.back();
            listSpan.pop_back();
            const Key&    first    = listKey[span._first];
            const Key&    last     = listKey[span._last];
            const float32 duration = last._time - first._time;
            size_t        farthest = span._first;
            float32       maxError = tolerance;
            for ( size_t keyIndex = span._first + 1; keyIndex < span._last; ++keyIndex )
            {
                // 길이가 0 인 구간(시각이 같은 키들)은 보간할 수 없다 — 안쪽 키를 모두 남긴다.
                if ( duration <= 0.0f )
                {
                    listKept[keyIndex] = SW_TRUE;
                    continue;
                }
                const Key&    key   = listKey[keyIndex];
                const float32 error = MathUtil::abs( key._value - MathUtil::lerp( first._value, last._value, ( key._time - first._time ) / duration ) );
                if ( error > maxError )
                {
                    maxError = error;
                    farthest = keyIndex;
                }
            }
            if ( farthest == span._first )
                continue; // 안쪽 키가 모두 허용 오차 안이다 — 양 끝만 남는다
            listKept[farthest] = SW_TRUE;
            listSpan.push_back( KeySpan{ span._first, farthest } );
            listSpan.push_back( KeySpan{ farthest, span._last } );
        }

        size_t keptCount = 0;
        for ( size_t keyIndex = 0; keyIndex < keyCount; ++keyIndex )
        {
            if ( listKept[keyIndex] == SW_FALSE )
                continue;
            listKey[keptCount] = listKey[keyIndex];
            ++keptCount;
        }
        listKey.resize( keptCount );
        return static_cast<uint32>( keyCount - keptCount );
    }

    bool ModelImportAnimation::readClipData( const AbsolutePath& sourcePath, unordered_map<string, ClipTrackContent>& outMapExtra )
    {
        outMapExtra.clear();
        const AbsolutePath clipDataPath = ModelImporter::makeClipDataPath( sourcePath );
        string             text;
        const ReadResult   fileRead = FileUtil::readOptionalTextFile( clipDataPath, text ); // 원본 모델 옆 디스크 파일이라 디스크 입구로 읽는다
        if ( fileRead != ReadResult::Read )
            return fileRead == ReadResult::Missing;
        const auto [file, bRead] = JSONFields::readText<ModelClipDataFile>( text, clipDataPath.str() );
        if ( bRead == false )
            return false;
        for ( const auto& [clipName, clip] : file._mapClip )
        {
            ClipTrackContent extra{};
            extra._loopMode = clip._loopMode;
            // 쿠킹된 클립은 반복 여부 한 비트만 담으므로 왕복은 받지 않는다.
            if ( clip._loopMode == LoopMode::PingPong )
            {
                SW_LOG_ERROR_ID( "ModelImporter.ClipDataLoopModeNot", "Clip data '%#': loopMode of '%#' must be Once or Loop", clipDataPath.str(), clipName );
                return false;
            }
            for ( const ModelClipDataNotify& notify : clip._listNotify )
            {
                AnimationNotifyEvent event{};
                event._name     = notify._name;
                event._time     = notify._time;
                event._duration = notify._duration;
                extra._listNotify.push_back( event );
            }
            for ( const auto& [curveName, curveData] : clip._mapCurve )
            {
                AnimationClipCurve curve{};
                curve._name = hashed_string( curveName );
                for ( const ModelClipDataCurveKey& key : curveData._listKey )
                {
                    // 곡선 평가는 시각 순서를 믿고 이분 탐색한다. 값도 유한해야 한다.
                    const float32* pPrevious = curve._listKey.empty() ? nullptr : &curve._listKey.back()._time;
                    if ( isValidNextKeyTime( pPrevious, key._time ) == false || MathUtil::isFinite( key._value ) == false )
                    {
                        SW_LOG_ERROR_ID( "ModelImporter.ClipDataCurveKeyTime", "클립 데이터 '%#': 곡선 '%#' 의 키 %# 은 시각이 0 이상 %# 초 이하로 앞 키보다 크고 값이 유한해야 합니다", clipDataPath.str(), curveName,
                                         static_cast<uint32>( curve._listKey.size() ), kMaxKeyTime.toSecondsFloat32() );
                        return false;
                    }
                    curve._listKey.push_back( AnimationClipCurve::Key{ key._time, key._value } );
                }
                extra._listCurve.push_back( std::move( curve ) );
            }
            outMapExtra.emplace( clipName, std::move( extra ) );
        }
        return true;
    }

    JSONValue ModelImportAnimation::makeClipTable( JSONDocument& document )
    {
        const ModelClipDataFile fileShape{};
        const JSONValue         clips = document.makeObject().set( XMLFields::getFieldAttributeName( fileShape, fileShape._mapClip ) );
        clips.setObject();
        return clips;
    }

    void ModelImportAnimation::writeClipExtra( const JSONValue& clip, const ClipTrackContent& content )
    {
        // `readClipData` 의 거꾸로다 — 읽는 형식에 옮겨 담고 그 형식이 키 이름과 값 꼴을 쓴다. 비어 있는 칸(반복 · 알림 · 곡선)은 기본값이라 적지 않는다.
        ModelClipDataClip clipData{};
        clipData._loopMode = content._loopMode;
        clipData._listNotify.reserve( content._listNotify.size() );
        for ( const AnimationNotifyEvent& event : content._listNotify )
        {
            ModelClipDataNotify notify{};
            notify._name     = event._name;
            notify._time     = event._time;
            notify._duration = event._duration;
            clipData._listNotify.push_back( notify );
        }
        for ( const AnimationClipCurve& curve : content._listCurve )
        {
            ModelClipDataCurve curveData{};
            curveData._listKey.reserve( curve._listKey.size() );
            for ( const AnimationClipCurve::Key& key : curve._listKey )
            {
                ModelClipDataCurveKey keyData{};
                keyData._time  = key._time;
                keyData._value = key._value;
                curveData._listKey.push_back( keyData );
            }
            clipData._mapCurve.emplace( string( curve._name.view() ), std::move( curveData ) );
        }
        clip.setObject();
        JSONFields::writeProperties( clip, clipData );
    }
} // namespace sw::editor

#include "ModelImportAnimation.cpp.gen.inl"
