/**
 * @file LeaderBoneMap.h
 * @brief 리더 포즈를 따르는 유닛의 본 → 리더 본 표입니다. 스켈레톤이 다른 부품이 리더의 로컬 포즈를 본 이름으로 받습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Identity/IdentityToken.h"

namespace sw
{
    class Pose;
    class Skeleton;

    /**
     * @class LeaderBoneMap
     * @brief 리더 스켈레톤이 바뀐 때만 본 이름을 다시 찾습니다. 자기 스켈레톤이나 리더가 바뀌면 유닛이 `invalidate` 를 부릅니다.
     */
    class LeaderBoneMap
    {
    public:
        void invalidate() { _leaderSkeletonID.reset(); }
        /**
         * @brief 필요하면 표를 다시 짓습니다. 리더에 없는 본은 비워 두고, 그래도 되는 본(변형이 붙인 본 · 부품 스켈레톤)이 아니면 오류를 남깁니다.
         * @param sourceLabel 오류에 쓸 스켈레톤 이름입니다.
         */
        void refresh( const Skeleton& skeleton, const Skeleton& leaderSkeleton, const string& sourceLabel );
        /** @brief 표가 있는 본만 @p leaderPose 의 로컬 변환으로 덮습니다. */
        void copyPose( const Pose& leaderPose, Pose& inoutPose ) const;

    private:
        vector<optional<uint32>> _listLeaderBone{};   ///< 내 본에서 리더 본으로 가는 인덱스(리더에 없으면 없음)
        IdentityToken            _leaderSkeletonID{}; ///< 표를 만든 리더 스켈레톤의 내용 토큰(`Skeleton::getContentID`)
    };
} // namespace sw
