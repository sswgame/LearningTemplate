/**
 * @file BoneLODMasks.h
 * @brief 유닛 하나의 본 LOD 상태입니다. 표와 마스크를 짓는 규칙은 `SkeletonBoneLOD.h` 에 있습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Mesh;
    class Skeleton;
    class SkeletonBoneLOD;
    class SkeletonBoneLODMaskCache;
    struct SkeletonBoneLODMaskSet;

    /**
     * @class BoneLODMasks
     * @brief 유닛 하나의 본 LOD 입니다 — 본 LOD 표, 사용처가 알린 핵심 본, 둘로 지은 단계별 마스크. 언리얼 `USkinnedMeshComponent` 의 필수 본 목록 자리입니다.
     * @details 마스크는 표 · 스켈레톤 · 스킨 원본 메시 · 핵심 본이 바뀐 때만 `refresh` 가 다시 짓는다. 유닛은 모른다 — 짓는 재료와 지금 단계는 부르는 쪽이 넘긴다.
     *          마스크 찾기가 본 샘플마다 불려 포인터 없이 유닛 안에 값으로 둔다. 핵심 본 구독이 이 객체를 가리키므로 옮기지 않는다.
     */
    REFLECT( DevReflect )
    class SW_API BoneLODMasks
    {
    public:
        REFLECT_BODY( DevReflect );

        BoneLODMasks();

        /** @brief 본 LOD 표입니다(없으면 nullptr). */
        const SkeletonBoneLOD* findTable() const { return _table.get(); }
        /** @brief 본 LOD 표를 바꿉니다(nullptr 이면 표 없음). 마스크는 다음 `refresh` 가 짓습니다. */
        void setTable( shared_ptr<const SkeletonBoneLOD> table );
        /** @brief 스켈레톤이 바뀌었습니다. 내용 토큰이 같아도 다음 `refresh` 가 다시 짓습니다. */
        void invalidateSkeleton() { _skeletonID.reset(); }
        /**
         * @brief 재료가 바뀌었으면 단계별 마스크를 다시 짓습니다(워커 — 자기 칸과 잠그는 캐시만 쓴다).
         * @param bDataSkeleton 거짓(암묵 스켈레톤 — 본이 하나라 뺄 것이 없다)이면 마스크를 비웁니다.
         * @param pMesh 스킨 원본 메시입니다(없으면 nullptr).
         * @param pCache 재료가 같은 유닛과 마스크를 나누는 캐시입니다. nullptr(매니저에 붙기 전)이면 혼자 짓습니다.
         */
        void refresh( const Skeleton& skeleton, bool bDataSkeleton, const Mesh* pMesh, SkeletonBoneLODMaskCache* pCache, string_view sourceLabel );
        /** @brief 핵심 본을 알리고 구독을 돌려줍니다(`SkeletalMeshComponent::requireBones`). */
        [[nodiscard]] Subscription requireBones( vector<hashed_string> listBone );

        /** @brief 마스크 단계 수입니다(0 이면 본 LOD 없음). */
        uint32 getMaskCount() const;
        /**
         * @brief 단계 @p level 의 본 마스크(본 수 @p boneCount 크기)입니다. 모든 본을 평가하면 nullptr 입니다.
         * @param bHasDependents 이 포즈를 읽는 유닛이 있으면 true 입니다. 자동 마스크는 이 메시만 보고 지어 그때는 쓰지 않습니다.
         */
        const uint8* findMask( uint32 level, uint32 boneCount, bool bHasDependents ) const;
        /** @brief 같은 인자의 `findMask` 가 남기는 본 수입니다(마스크가 없으면 @p boneCount). */
        uint32 getEvaluatedBoneCount( uint32 level, uint32 boneCount, bool bHasDependents ) const;

    private:
        /** @brief 사용처 하나가 알린 핵심 본입니다. */
        struct Requirement
        {
            uint64                _id{ 0 };
            vector<hashed_string> _listBone{};
        };

        /** @brief 핵심 본 구독 @p id 가 풀렸습니다. */
        void releaseRequirement( uint64 id );

    private:
        SharedAssetRef<SkeletonBoneLOD> _table;
        PROPERTY( NoSave )
        shared_ptr<const SkeletonBoneLODMaskSet> _maskSet;         ///< 마스크 한 벌(재료가 같은 유닛이 함께 쓴다)
        IdentityToken                            _tableRevision;   ///< 마스크를 만든 표의 내용 토큰이다
        IdentityToken                            _skeletonID;      ///< 마스크를 만든 스켈레톤의 내용 토큰이다(비면 다시 만든다)
        IdentityToken                            _meshContentID;   ///< 마스크를 만든 스킨 원본 메시의 내용 토큰이다
        vector<Requirement>                      _listRequirement; ///< 사용처가 알린 핵심 본(구독 순서)
        vector<hashed_string>                    _listUserBone;    ///< 마스크를 만든 사용처 본(구독 순서로 이은 것) — 구독이 바뀌어도 이 목록이 같으면 다시 짓지 않는다
        Subscription::Target<uint64>             _requirementSubscriptionTarget;
        IDAllocator<uint64>                      _requirementIDAllocator;
        uint8                                    _bRequirementDirty : 1; ///< 핵심 본 구독이나 표가 바뀌었다 — 다음 `refresh` 가 본을 다시 모아 견준다
        [[maybe_unused]] uint8                   _reserved          : 7;
    };
} // namespace sw
