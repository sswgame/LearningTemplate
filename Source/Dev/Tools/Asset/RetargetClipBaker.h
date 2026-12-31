/**
 * @file RetargetClipBaker.h
 * @brief 클립 하나를 리타깃 프로필의 대상 스켈레톤 클립으로 굽는 오프라인 베이크입니다(파일에서 파일로). 포즈를 옮기는 일은 런타임 `PoseRetargeter` 가 합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/BakeStepList.h"

namespace sw
{
    class AnimationClip;
    class IAnimationCodec;
    class PoseRetargeter;
    class Skeleton;

    /**
     * @class RetargetClipBaker
     * @brief 리타깃 클립 굽기 단계입니다. 키는 판을 섞은 `BakeStepList<RetargetClipBaker>` 값에서만 나온다(`BakeStepList.h`).
     */
    class SW_DEV_TOOLS_API RetargetClipBaker
    {
    public:
        /** @brief 굽기의 판입니다. 구운 클립의 바이트가 바뀌는 수정(샘플율 · 코덱 설정 · 옮기는 규칙)이면 올린다. 가져오기 스탬프(`<구운 클립>.stamp`)가 어긋나 다시 굽는다. */
        static constexpr uint32 kBakeVersion = 0;

        /**
         * @brief 파일에서 파일로 베이크합니다. 프로필(`*.retarget.xml`)이 지정한 두 스켈레톤을 읽고, 원본 클립을 30 Hz 로 샘플해 원본과 같은 코덱으로
         *        압축한 뒤 @p outClipPath 에 씁니다. 가져오기(`ModelImporter::bakeRetargetedClips`)와 `App --bake-retarget=<프로필>,<원본 클립>,<출력 클립>` 이 호출합니다.
         */
        [[nodiscard]] static bool bakeClipFile( const BakeStepKey<RetargetClipBaker>& key, const AssetID& profileID, const AssetID& sourceClipID, string_view outClipPath );

    private:
        /**
         * @brief 원본 클립을 샘플해 묶은 리타기터 @p retargeter 로 옮기고, 대상 스켈레톤 트랙(본 이름)의 클립으로 압축합니다. 알림, 커브, 반복, 루트 모션
         *        트랙(이름으로 짝지음)을 옮깁니다. 파일로 쓰는 일은 `bakeClipFile` 이 합니다.
         */
        [[nodiscard]] static bool bakeClip( PoseRetargeter& retargeter, const AnimationClip& sourceClip, const Skeleton& sourceSkeleton, const Skeleton& targetSkeleton,
                                            const IAnimationCodec& codec, AnimationClip& outClip );
    };
} // namespace sw
