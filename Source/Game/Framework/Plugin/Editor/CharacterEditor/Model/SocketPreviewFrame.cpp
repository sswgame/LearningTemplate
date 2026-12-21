#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/SocketPreviewFrame.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Character/PoseModifier/CharacterPoseUtil.h"
#include "Engine/Character/Socket/SocketSet.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw::editor
{
    SocketPreviewFrame::SocketPreviewFrame()
        : _bindBones{}
        , _poseBones{}
        , _table{}
        , _resolveError{}
        , _resolvedRevision{ 0 }
        , _bTableValid{ SW_FALSE }
        , _bResolved{ SW_FALSE }
    {
    }

    bool SocketPreviewFrame::isSameBones( const CharacterBoneArray& bones, const Skeleton& skeleton )
    {
        const uint32 boneCount = skeleton.getBoneCount();
        if ( bones.getBoneCount() != boneCount )
            return false;
        for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const SkeletonBone& bone        = skeleton.getBone( boneIndex );
            const bool          bSameName   = bones._listName[boneIndex] == bone._name;
            const bool          bSameParent = bones._listParent[boneIndex] == bone._parentIndex;
            if ( bSameName == false || bSameParent == false )
                return false;
        }
        return true;
    }

    void SocketPreviewFrame::refreshPose( const SkeletalMeshComponent& unit )
    {
        const Skeleton& skeleton = unit.getSkeleton();
        if ( isSameBones( _bindBones, skeleton ) == false )
        {
            CharacterPoseUtil::makeBindBones( skeleton, _bindBones );
            _poseBones   = _bindBones;
            _bTableValid = SW_FALSE;
        }
        if ( CharacterPoseUtil::copyUnitPose( unit, _poseBones ) == false )
            _poseBones._listModel = _bindBones._listModel; // 포즈가 아직 없으면 바인드 포즈 그대로 둔다(정상)
    }

    bool SocketPreviewFrame::resolve( const SocketSet& sockets, uint32 revision )
    {
        if ( _bTableValid == SW_TRUE && _resolvedRevision == revision )
            return _bResolved == SW_TRUE;
        ValidationContext issues;
        _table.beginResolve();
        const bool bResolved = _table.addUnit( hashed_string{}, 0, sockets, _bindBones, nullptr, issues );
        _table.endResolve();
        _resolveError     = bResolved ? string{} : issues.joinMessages();
        _resolvedRevision = revision;
        _bResolved        = bResolved ? SW_TRUE : SW_FALSE;
        _bTableValid      = SW_TRUE;
        return bResolved;
    }
} // namespace sw::editor
