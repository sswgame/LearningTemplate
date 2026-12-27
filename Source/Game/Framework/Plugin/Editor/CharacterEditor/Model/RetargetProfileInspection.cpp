#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/RetargetProfileInspection.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/fixed_string.h"

#include "Engine/Animation/Retarget/PoseRetargeter.h"
#include "Engine/Animation/Retarget/RetargetProfile.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

namespace sw::editor
{
    namespace
    {
        struct RetargetProfileInspectionInternal
        {
            /** @brief 레퍼런스 포즈에서 이름 사슬의 마디 길이 합(m)입니다. 모르는 본은 건너뜁니다(묶기가 이미 오류로 거른다). */
            static float32 computeChainLength( const Skeleton& skeleton, const vector<hashed_string>& bones )
            {
                const vector<float4x4>& models = skeleton.getReferenceModel();
                float32                 length = 0.0f;
                optional<uint32>        previous{};
                for ( const hashed_string& name : bones )
                {
                    // 없는 본은 `validateBone` 이 문제 줄로 알린다 — 길이는 있는 본만 잇는다.
                    const optional<uint32> bone = skeleton.findBoneIndex( name );
                    if ( bone.has_value() == false )
                        continue;
                    if ( previous.has_value() )
                        length += ( models[*bone].getTranslation() - models[*previous].getTranslation() ).getLength();
                    previous = bone;
                }
                return length;
            }

            /** @brief @p name 이 스켈레톤에 있는지 보고, 없으면 까닭을 한 줄 남깁니다. */
            static void validateBone( const Skeleton& skeleton, const hashed_string& name, string_view where, const utf8* pSide, vector<string>& outProblems )
            {
                if ( name.empty() )
                {
                    StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( outProblems, "%#: no %# bone is set", where, pSide );
                    return;
                }
                if ( skeleton.findBoneIndex( name ).has_value() )
                    return;
                StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( outProblems, "%#: the %# skeleton has no bone '%#'", where, pSide, name.c_str() );
            }

            /** @brief 사슬 문제 한 줄(`Chain '<이름>': <내용>`)을 목록에 더합니다. */
            static void addChainLine( const RetargetChain& chain, const utf8* pText, vector<string>& outList )
            {
                StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( outList, "Chain '%#': %#", chain._name.c_str(), pText );
            }

            /** @brief 런타임 묶기가 거절할 이름을 모두 모읍니다(리타기터는 첫 하나에서 멈추고 로그만 남긴다). */
            static void collectProblems( const RetargetProfile& profile, const Skeleton& source, const Skeleton& target, vector<string>& outProblems )
            {
                validateBone( source, profile.getSourceRoot(), "Root", "source", outProblems );
                validateBone( target, profile.getTargetRoot(), "Root", "target", outProblems );
                validateBone( source, profile.getSourcePelvis(), "Pelvis", "source", outProblems );
                validateBone( target, profile.getTargetPelvis(), "Pelvis", "target", outProblems );
                for ( const RetargetChain& chain : profile.getChains() )
                {
                    fixed_string<constant::buffer::kMax128> label;
                    formatTruncated( label, "Chain '%#'", chain._name.c_str() );
                    if ( chain._sourceBones.empty() )
                        addChainLine( chain, "no source bones", outProblems );
                    if ( chain._targetBones.empty() )
                        addChainLine( chain, "no target bones", outProblems );
                    for ( const hashed_string& name : chain._sourceBones )
                    {
                        validateBone( source, name, label.view(), "source", outProblems );
                    }
                    for ( const hashed_string& name : chain._targetBones )
                    {
                        validateBone( target, name, label.view(), "target", outProblems );
                    }
                }
                for ( const RetargetBonePair& pair : profile.getBonePairs() )
                {
                    validateBone( source, pair._source, "Bone map", "source", outProblems );
                    validateBone( target, pair._target, "Bone map", "target", outProblems );
                }
                for ( const RetargetPoseBone& poseBone : profile.getTargetPose() )
                {
                    validateBone( target, poseBone._bone, "Retarget pose", "target", outProblems );
                }
            }

            /** @brief @p ancestor 가 @p bone 의 조상이면 true 입니다. */
            static bool isAncestor( const Skeleton& skeleton, uint32 ancestor, uint32 bone )
            {
                const vector<int32>& parents = skeleton.getParentIndices();
                for ( int32 current = parents[bone]; current >= 0; current = parents[static_cast<size_t>( current )] )
                {
                    if ( static_cast<uint32>( current ) == ancestor )
                        return true;
                }
                return false;
            }

            /** @brief 본 목록이 뿌리에서 끝으로 부모 줄을 따라가면 true 입니다. 뒤집어 적으면 묶이기는 해도 팔다리가 거꾸로 짝지어진다(언리얼은 사슬을 이어진 본으로만 받는다). */
            static bool isRootToEnd( const Skeleton& skeleton, const vector<hashed_string>& bones )
            {
                for ( size_t index = 1; index < bones.size(); ++index )
                {
                    // 없는 본은 `validateBone` 이 따로 알린다 — 그 사슬은 뿌리 → 끝 순서를 말할 수 없다.
                    const optional<uint32> ancestor   = skeleton.findBoneIndex( bones[index - 1] );
                    const optional<uint32> bone       = skeleton.findBoneIndex( bones[index] );
                    const bool             bBothFound = ancestor.has_value() && bone.has_value();
                    if ( bBothFound == false || isAncestor( skeleton, *ancestor, *bone ) == false )
                        return false;
                }
                return true;
            }

            /** @brief 대상 본 하나를 짝 목록에 넣고, 이미 있으면 "앞 짝이 이긴다" 경고를 남깁니다(`PoseRetargeter::populatePairs` 가 말없이 버리는 줄). */
            static void claimTarget( const hashed_string& name, vector<hashed_string>& inoutClaimedList, vector<string>& outWarnings )
            {
                if ( VectorUtil::addUnique( inoutClaimedList, name ) )
                    return;
                StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( outWarnings, "Target bone '%#' is mapped more than once - the first mapping wins", name.c_str() );
            }

            /** @brief 이름이 다 맞은 프로필에서 묶이지만 뜻대로 돌지 않을 곳을 모읍니다. */
            static void collectWarnings( const RetargetProfile& profile, const Skeleton& source, const Skeleton& target, vector<string>& outWarnings )
            {
                vector<hashed_string> claimedList;
                claimTarget( profile.getTargetRoot(), claimedList, outWarnings );
                claimTarget( profile.getTargetPelvis(), claimedList, outWarnings );
                for ( const RetargetChain& chain : profile.getChains() )
                {
                    if ( isRootToEnd( source, chain._sourceBones ) == false )
                        addChainLine( chain, "the source bones do not run from root to end", outWarnings );
                    if ( isRootToEnd( target, chain._targetBones ) == false )
                        addChainLine( chain, "the target bones do not run from root to end", outWarnings );
                    if ( chain._bIKGoal && chain._targetBones.size() < 2 )
                        addChainLine( chain, "an IK goal needs at least two target bones - it is ignored", outWarnings );
                    for ( const hashed_string& name : chain._targetBones )
                    {
                        claimTarget( name, claimedList, outWarnings );
                    }
                }
                for ( const RetargetBonePair& pair : profile.getBonePairs() )
                {
                    claimTarget( pair._target, claimedList, outWarnings );
                }
            }
        };
    } // namespace

    expected<void> RetargetProfileInspection::inspect( const RetargetProfile& profile, RetargetProfileInspection& outInspection )
    {
        // 스켈레톤은 런타임과 같은 공유 캐시의 한 벌을 읽는다(빈 경로는 읽지 않는다 — nullptr).
        const shared_ptr<const Skeleton> pSourceSkeleton = SharedAssetCache<Skeleton>::acquire( profile.getSourceSkeletonPath() ).snapshot();
        const shared_ptr<const Skeleton> pTargetSkeleton = SharedAssetCache<Skeleton>::acquire( profile.getTargetSkeletonPath() ).snapshot();
        return inspect( profile, pSourceSkeleton.get(), pTargetSkeleton.get(), outInspection );
    }

    expected<void> RetargetProfileInspection::inspect( const RetargetProfile& profile, const Skeleton* pSourceSkeleton, const Skeleton* pTargetSkeleton, RetargetProfileInspection& outInspection )
    {
        using Internal = RetargetProfileInspectionInternal;
        outInspection  = RetargetProfileInspection{};
        if ( pSourceSkeleton == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "The source skeleton could not be read", profile.getSourceSkeletonPath() } );
        if ( pTargetSkeleton == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "The target skeleton could not be read", profile.getTargetSkeletonPath() } );
        Internal::collectProblems( profile, *pSourceSkeleton, *pTargetSkeleton, outInspection._problems );
        if ( outInspection._problems.empty() == false )
            return unexpected( Error{ ErrorKind::NotFound, "The profile names a bone or field the skeletons do not have", outInspection._problems.front() } );
        // 런타임과 같은 검사 하나 — 묶이지 않으면 저장해도 쓸 수 없다. 이름은 위에서 다 봤으니 여기 오면 까닭은 리타기터의 로그에 있다.
        PoseRetargeter retargeter;
        if ( retargeter.initialize( profile, *pSourceSkeleton, *pTargetSkeleton, nullptr ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "The profile does not bind to the two skeletons - see the log" } );
        outInspection._heightRatio           = retargeter.getHeightRatio();
        outInspection._mappedTargetBoneCount = retargeter.getMappedBoneCount();
        outInspection._targetBoneCount       = pTargetSkeleton->getBoneCount();
        for ( const RetargetChain& chain : profile.getChains() )
        {
            RetargetChainInspection inspection{};
            inspection._name         = chain._name;
            inspection._sourceLength = Internal::computeChainLength( *pSourceSkeleton, chain._sourceBones );
            inspection._targetLength = Internal::computeChainLength( *pTargetSkeleton, chain._targetBones );
            outInspection._chains.push_back( inspection );
        }
        Internal::collectWarnings( profile, *pSourceSkeleton, *pTargetSkeleton, outInspection._warnings );
        return {};
    }
} // namespace sw::editor
