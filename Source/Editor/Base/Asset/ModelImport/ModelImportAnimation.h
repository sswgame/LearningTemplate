/**
 * @file ModelImportAnimation.h
 * @brief 스켈레톤 노드, 애니메이션 채널 읽기 · 평가, 균일 리샘플, 모프 가중치 곡선, 클립 부가 데이터(`<y>.clips.json`)를 읽습니다.
 * @note 임포터 내부 전용입니다. 공개 API 는 `ModelImporter.h` 입니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Skeletal/Pose.h"

#include <cgltf.h>

namespace sw
{
    struct AnimationRawClip;

    class JSONDocument;
    class JSONValue;
    class Skeleton;
} // namespace sw

namespace sw::editor
{
    /**
     * @struct ModelImportAnimation
     * @brief 스켈레톤 노드, 애니메이션 채널 읽기 · 평가, 균일 리샘플, 모프 가중치 곡선, 클립 부가 데이터(`<y>.clips.json`)를 읽습니다.
     */
    struct ModelImportAnimation
    {
        /** @brief 애니메이션 채널 하나를 통째로 읽은 것입니다. 키 시각, 값, 보간 방식을 담습니다. */
        struct ChannelData
        {
            vector<float32>          _listTime;
            vector<float32>          _listValue;
            uint32                   _componentCount{ 0 };
            cgltf_interpolation_type _interpolation{ cgltf_interpolation_type_linear };
        };

        /** @brief 한 관절의 이동, 회전, 스케일 채널입니다. 채널이 없으면 비어 있습니다. */
        struct JointChannels
        {
            ChannelData _translation;
            ChannelData _rotation;
            ChannelData _scale;
        };

        /** @brief 부가 데이터(`<y>.clips.json`)에 적힌 클립 하나의 설정입니다. */
        struct ClipExtra
        {
            vector<AnimationNotifyEvent> _listNotify;
            vector<AnimationClipCurve>   _listCurve;
            optional<LoopMode>           _loopMode{}; ///< 적지 않았으면 값이 없다(클립 기본을 쓴다). `Once` 또는 `Loop` 다
        };

        /** @brief 노드의 로컬 TRS 를 glTF 공간으로 읽습니다. 행렬로 적힌 노드는 분해합니다. */
        static BoneTransform readNodeLocal( const cgltf_node& node );

        /** @brief 노드에서 가장 가까운 조상 중 관절 표(@p mapJoint — 본 번호 · 슬롯 번호 어느 쪽이든 키만 본다)에 든 것을 찾습니다(자기 자신은 제외). 없으면 nullptr 입니다. */
        template <typename TJointValue>
        static const cgltf_node* findJointAncestor( const cgltf_node& node, const unordered_map<const cgltf_node*, TJointValue>& mapJoint )
        {
            for ( const cgltf_node* pParent = node.parent; pParent != nullptr; pParent = pParent->parent )
            {
                if ( ContainerUtil::contains( mapJoint, pParent ) )
                    return pParent;
            }
            return nullptr;
        }

        /** @brief 키 시각의 상한입니다. 리샘플 · 곡선 길이가 이 값을 넘는 원본은 손상으로 보고 거절한다(큰 시각 하나가 표본 수만큼 할당한다). */
        static constexpr Duration kMaxKeyTime = Duration::fromSeconds( 3600 );
        /** @brief 클립 하나의 리샘플 구간 수 상한입니다(관절마다 이만큼 표본을 할당한다). 30 Hz 로 한 시간을 조금 넘는다. */
        static constexpr uint32 kMaxSampleIntervalCount = 1u << 17;

        /** @brief 키 시각 @p time 이 앞 키 @p pPrevious(첫 키면 nullptr) 뒤에 올 수 있으면 true 입니다. glTF 규칙(유한 · 0 이상 · 순증가)에 `kMaxKeyTime` 상한을 더한다. */
        [[nodiscard]] static bool isValidNextKeyTime( const float32* pPrevious, float32 time );

        /**
         * @brief 길이 × 표본율 @p sampleSpan 을 올림한 구간 수입니다(1 이상).
         * @return 유한하지 않거나 `kMaxSampleIntervalCount` 를 넘으면 빈 값입니다(NaN 이 정수 변환 단언에 닿거나 큰 값이 거대한 할당이 되지 않게 한다).
         */
        [[nodiscard]] static optional<uint32> tryCountSampleIntervals( float32 sampleSpan );

        /** @brief 채널 하나의 키 시각과 값을 접근자 단위로 통째로 읽습니다. 접근자를 읽지 못하거나 키 시각이 `isValidNextKeyTime` 을 어기면 false 입니다. */
        [[nodiscard]] static bool readChannel( const cgltf_animation_sampler& sampler, uint32 componentCount, ChannelData& outChannel );

        /**
         * @brief 채널을 @p time 에서 평가해 값을 구합니다. glTF 보간을 따르며, LINEAR 는 회전이면 slerp, STEP 은 계단, CUBICSPLINE 은 에르미트입니다. 키가 없으면 false 입니다.
         * @details CUBICSPLINE 의 출력은 키마다 (들어오는 접선, 값, 나가는 접선) 셋이다. 접선에 키 간격을 곱해 에르미트 기저로 섞는다.
         */
        static bool evaluateChannel( const ChannelData& channel, float32 time, bool bRotation, float32* pOutValue );

        /** @brief 관절 하나를 @p time 에서 샘플링합니다(glTF 공간). 채널이 없는 성분은 노드의 레스트 값을 씁니다. */
        static BoneTransform sampleJoint( const JointChannels& channels, const BoneTransform& rest, float32 time );

        /** @brief 채널의 마지막 키 시각을 반환합니다. */
        static float32 findLastTime( const ChannelData& channel );

        /**
         * @brief glTF 애니메이션 하나를 관절마다 균일한 간격으로 다시 샘플링합니다. 샘플 레이트는 길이를 정확히 나누도록 조금 조정합니다(마지막 샘플이 끝 시각이 된다).
         * @return 채널 접근자를 읽지 못하거나 표본 수가 `kMaxSampleIntervalCount` 를 넘으면 false 입니다.
         */
        [[nodiscard]] static bool resampleAnimation( const cgltf_animation& animation, const Skeleton& skeleton, const unordered_map<const cgltf_node*, int32>& mapJointBone,
                                                     const vector<BoneTransform>& listRest, const vector<float4x4>& listParentOffset, float32 sampleRate, Duration minimumDuration,
                                                     AnimationRawClip& outRawClip );

        /**
         * @brief 애니메이션의 모프 가중치 채널(`weights`)을 타깃 이름의 커브로 읽습니다. 커브 이름은 모프 타깃 이름이며, 런타임이 이름으로 유닛의 모프 가중치에 연결합니다.
         * @details 출력은 키마다 타깃 수만큼의 스칼라이다(CUBICSPLINE 은 접선, 값, 접선 셋). 선형과 계단은 키 시각 그대로 읽고, 큐빅은 샘플 레이트로 다시 샘플링한다.
         * @param outDuration 가중치 채널의 마지막 키 시각입니다. 클립 길이의 하한이 됩니다.
         * @return 채널 접근자를 읽지 못하거나, 키 시각이 틀렸거나, 값이 키 수보다 모자라면 false 입니다.
         */
        [[nodiscard]] static bool readMorphWeightCurves( const cgltf_animation& animation, float32 sampleRate, vector<AnimationClipCurve>& outListCurve, float32& outDuration );

        /**
         * @brief 부가 데이터(`<y>.clips.json`)를 읽습니다. 파일이 없으면 빈 맵으로 true 를 반환하고, 모르는 키나 잘못된 값이 있으면 false 를 반환합니다.
         * @details 형식은 `{ "clips": { "<클립>": { "loopMode": "Loop", "notifies": [ { "name", "time", "duration" } ], "curves": { "<곡선>": { "keys": [ { "time", "value" } ] } } } } }` 이다(시각은 초).
         *          형식이 틀린 칸과 순증가하지 않는 곡선 시각도 오류다. 조용히 버리면 적은 알림 · 곡선이 말없이 빠진다.
         */
        [[nodiscard]] static bool readClipData( const AbsolutePath& sourcePath, unordered_map<string, ClipExtra>& outMapExtra );

        /** @brief 문서 @p document 의 뿌리를 부가 데이터 파일의 클립 표로 만들어 돌려줍니다. 돌려준 객체에 클립 이름으로 줄을 더하고 `writeClipExtra` 로 채웁니다. */
        [[nodiscard]] static JSONValue makeClipTable( JSONDocument& document );

        /**
         * @brief 클립 하나의 부가 데이터를 객체 @p clip 에 적습니다. `readClipData` 의 짝이라 키 이름을 읽기와 같은 반사 형식에서 얻습니다(칸을 고치면 둘이 함께 따라온다).
         * @details 값이 없는 칸(반복 방식 없음 · 빈 알림 · 빈 곡선 · 0 인 알림 길이)은 적지 않는다. 수는 반올림하지 않는다(`StringUtil::toWrittenDouble`) — 자릿수를 줄이면 서로 다른 두 키의 시각이 파일에서 같아져 읽기의 순증가 검사가 진다.
         *          인자는 `ClipExtra` 의 세 칸이다. 편집 모델은 같은 칸을 제 형식으로 들어(이 헤더가 cgltf 를 끌어 모델 헤더가 include 하지 않는다) 칸으로 받는다.
         */
        static void writeClipExtra( const JSONValue& clip, const optional<LoopMode>& loopMode, const vector<AnimationNotifyEvent>& listNotify, const vector<AnimationClipCurve>& listCurve );
    };
} // namespace sw::editor
