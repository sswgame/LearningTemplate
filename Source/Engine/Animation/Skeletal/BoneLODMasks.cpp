#include "pch.h"

#include "Engine/Animation/Skeletal/BoneLODMasks.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Animation/Skeletal/SkeletonBoneLOD.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"

namespace sw
{
    /**
     * @brief `-gv_animationBoneLOD=0` — 본 LOD 마스크(손 표 · 메시 LOD 자동)를 끕니다. 시나리오가 켜고 끈 두 장 · 풀어낸 본 수(`Animation.EvaluatedBones`)를 견줍니다.
     */
    SW_GLOBAL_VARIABLE( int32, gv_animationBoneLOD, 1, "Bone LOD masks: skip bones the drawn mesh LOD does not use (0 = evaluate every bone)" );

    BoneLODMasks::BoneLODMasks()
        : _table{}
        , _maskSet{}
        , _tableRevision{}
        , _skeletonID{}
        , _meshContentID{}
        , _listRequirement{}
        , _listUserBone{}
        , _requirementSubscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &BoneLODMasks::releaseRequirement, this ) }
        , _requirementIDAllocator{}
        , _bRequirementDirty{ SW_TRUE }
        , _reserved{ 0 }
    {
    }

    void BoneLODMasks::setTable( shared_ptr<const SkeletonBoneLOD> table )
    {
        _table             = SharedAssetRef<SkeletonBoneLOD>{ std::move( table ) };
        _bRequirementDirty = SW_TRUE;
    }

    void BoneLODMasks::refresh( const Skeleton& skeleton, bool bDataSkeleton, const Mesh* pMesh, SkeletonBoneLODMaskCache* pCache, string_view sourceLabel )
    {
        // 유닛마다 프레임마다 묻는다. 토큰을 복사하면 유닛들이 함께 쓰는 메시 · 표의 참조 수를 워커들이 다투므로 키로 견준다(지난 토큰은 이 객체가 쥐고 있어 주소가 다시 쓰이지 않는다).
        const SkeletonBoneLOD* const pTable      = _table.get();
        const uint64                 tableKey    = pTable != nullptr ? pTable->getRevision().getKey() : 0u;
        const uint64                 meshKey     = pMesh != nullptr ? pMesh->getContentID().getKey() : 0u;
        const bool                   bSameAssets = _tableRevision.getKey() == tableKey && _skeletonID == skeleton.getContentID() && _meshContentID.getKey() == meshKey;
        if ( _bRequirementDirty == SW_FALSE && bSameAssets )
            return;
        // 구독이 바뀐 프레임에만 본을 다시 모은다. 같은 본을 다시 낸 구독(외형 조립은 조립마다 소켓 본을 새로 낸다)은 마스크가 같아 짓지 않는다 —
        // 차림 교체 200 명에서 교체 프레임마다 200 번 다시 지었다(load/appearance_churn, `Task.Animation.boneLODMasks`).
        if ( _bRequirementDirty == SW_TRUE )
        {
            vector<hashed_string> listUserBone;
            for ( const Requirement& requirement : _listRequirement )
            {
                listUserBone.insert( listUserBone.end(), requirement._listBone.begin(), requirement._listBone.end() );
            }
            _bRequirementDirty = SW_FALSE;
            if ( bSameAssets && listUserBone == _listUserBone )
                return;
            _listUserBone = std::move( listUserBone );
        }
        SW_PROFILE_SCOPE( "Task.Animation.boneLODMasks" ); // 메시 · 스켈레톤 · 표 · 핵심 본이 바뀐 때만 온다(외형 교체)
        _tableRevision = pTable != nullptr ? pTable->getRevision() : IdentityToken{};
        _skeletonID    = skeleton.getContentID();
        _meshContentID = pMesh != nullptr ? pMesh->getContentID() : IdentityToken{};
        _maskSet       = nullptr;
        if ( bDataSkeleton == false )
            return;
        _maskSet = pCache != nullptr ? pCache->getOrCreate( skeleton, _table.get(), pMesh, _listUserBone, sourceLabel )
                                     : SkeletonBoneLODMaskCache::createMask( skeleton, _table.get(), pMesh, _listUserBone, sourceLabel );
    }

    Subscription BoneLODMasks::requireBones( vector<hashed_string> listBone )
    {
        const uint64 id = _requirementIDAllocator.allocate();
        _listRequirement.push_back( Requirement{ id, std::move( listBone ) } );
        _bRequirementDirty = SW_TRUE;
        return _requirementSubscriptionTarget.makeSubscription( id );
    }

    void BoneLODMasks::releaseRequirement( uint64 id )
    {
        if ( VectorUtil::removeIf( _listRequirement, [id]( const Requirement& requirement )
        { return requirement._id == id; } ) > 0 )
            _bRequirementDirty = SW_TRUE;
    }

    uint32 BoneLODMasks::getMaskCount() const
    {
        return _maskSet != nullptr ? static_cast<uint32>( _maskSet->_listMask.size() ) : 0u;
    }

    const uint8* BoneLODMasks::findMask( uint32 level, uint32 boneCount, bool bHasDependents ) const
    {
        // 자동 마스크는 이 메시만 보고 지었다 — 이 포즈를 읽는 유닛(리더를 따르는 부품 · 리그 대상)이 있으면 그 유닛이 쓰는 본을 모른다.
        const bool bOff = gv_animationBoneLOD == 0 || level == 0 || level > getMaskCount() || ( _maskSet->_bAuto == SW_TRUE && bHasDependents );
        if ( bOff )
            return nullptr;
        const vector<uint8>& mask = _maskSet->_listMask[level - 1];
        return mask.size() == boneCount ? mask.data() : nullptr;
    }

    uint32 BoneLODMasks::getEvaluatedBoneCount( uint32 level, uint32 boneCount, bool bHasDependents ) const
    {
        return findMask( level, boneCount, bHasDependents ) != nullptr ? _maskSet->_listBoneCount[level - 1u] : boneCount;
    }
} // namespace sw
