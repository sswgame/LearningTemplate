#include "pch.h"

#include "Engine/Animation/Facial/FacialRig.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/Logger.h"

#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"

namespace sw
{
    namespace
    {
        /** @brief 포즈 이름이 모두 비지 않았고 겹치지 않는지 봅니다. 어긋난 줄마다 오류를 남깁니다. */
        bool hasUniquePoseNames( const vector<FacialPose>& listPose, const utf8* pListName, string_view sourceLabel )
        {
            bool                         bValid = true;
            unordered_set<hashed_string> uniqueSeen;
            uniqueSeen.reserve( listPose.size() );
            for ( size_t poseIndex = 0; poseIndex < listPose.size(); ++poseIndex )
            {
                const hashed_string& name = listPose[poseIndex]._name;
                if ( name.empty() == false && uniqueSeen.insert( name ).second )
                    continue;
                SW_LOG_ERROR_ID( "FacialRig.FacialRigEntryNeeds", "Facial rig '%#': %# entry %# needs a unique, non-empty _name", sourceLabel, pListName, poseIndex );
                bValid = false;
            }
            return bValid;
        }
    } // namespace
} // namespace sw

namespace sw
{
    bool FacialRig::postLoad( string_view sourceLabel )
    {
        // 영 벡터를 정규화하지 않도록 검사가 먼저다.
        if ( validateFile( sourceLabel ) == false )
            return false;
        _gaze._forwardAxis = _gaze._forwardAxis.normalize();
        return true;
    }

    bool FacialRig::validateFile( string_view sourceLabel ) const
    {
        bool bValid = hasUniquePoseNames( _listExpression, "_listExpression", sourceLabel );
        if ( hasUniquePoseNames( _listViseme, "_listViseme", sourceLabel ) == false )
            bValid = false;
        const bool bInvalidBlinkSettings = _blink._minInterval <= Duration::zero() || _blink._maxInterval < _blink._minInterval || _blink._duration <= Duration::zero();
        if ( bInvalidBlinkSettings )
        {
            SW_LOG_ERROR_ID( "FacialRig.FacialRigBlinkIntervals", "Facial rig '%#': _blink intervals must be positive and ordered, _duration positive", sourceLabel );
            bValid = false;
        }
        if ( _gaze._saccadeMinInterval <= Duration::zero() || _gaze._saccadeMaxInterval < _gaze._saccadeMinInterval )
        {
            SW_LOG_ERROR_ID( "FacialRig.FacialRigGazeSaccade", "Facial rig '%#': _gaze saccade intervals must be positive and ordered", sourceLabel );
            bValid = false;
        }
        if ( _gaze._forwardAxis.dot( _gaze._forwardAxis ) <= 0.0f )
        {
            SW_LOG_ERROR_ID( "FacialRig.FacialRigGazeForwardAxis", "Facial rig '%#': _gaze._forwardAxis must not be zero", sourceLabel );
            bValid = false;
        }
        return bValid;
    }

    bool FacialRig::validate( const vector<hashed_string>& listMorphTargetName, const Skeleton& skeleton, string_view sourceLabel ) const
    {
        // 모프 타깃 이름은 한 번 집합으로 만든다 — 포즈 · 타깃마다 목록을 훑지 않는다.
        unordered_set<hashed_string> uniqueMorphTargetName;
        uniqueMorphTargetName.reserve( listMorphTargetName.size() );
        for ( const hashed_string& targetName : listMorphTargetName )
        {
            uniqueMorphTargetName.insert( targetName );
        }
        auto hasTarget = [&uniqueMorphTargetName]( const hashed_string& name )
        { return uniqueMorphTargetName.find( name ) != uniqueMorphTargetName.end(); };
        bool bValid          = true;
        auto validateTargets = [&]( const vector<FacialPose>& listPose )
        {
            for ( const FacialPose& pose : listPose )
            {
                for ( const FacialTargetWeight& target : pose._listTarget )
                {
                    if ( hasTarget( target._target ) )
                        continue;
                    SW_LOG_ERROR_ID( "FacialRig.FacialRigPoseNames", "Facial rig '%#': pose '%#' names morph target '%#' which the mesh does not have", sourceLabel, pose._name.c_str(),
                                     target._target.c_str() );
                    bValid = false;
                }
            }
        };
        validateTargets( _listExpression );
        // 표정 이름 = 표정 커브 이름이다. 타깃과 이름이 같으면(대소문자 무시) 그 커브가 타깃과 표정을 둘 다 움직인다.
        for ( const FacialPose& expression : _listExpression )
        {
            if ( hasTarget( expression._name ) == false )
                continue;
            SW_LOG_ERROR_ID( "FacialRig.FacialRigExpressionName", "Facial rig '%#': expression '%#' has the name of a morph target - a curve of that name would drive both", sourceLabel,
                             expression._name.c_str() );
            bValid = false;
        }
        validateTargets( _listViseme );
        for ( const hashed_string& target : _blink._listTarget )
        {
            if ( hasTarget( target ) )
                continue;
            SW_LOG_ERROR_ID( "FacialRig.FacialRigBlinkTarget", "Facial rig '%#': blink target '%#' is not a morph target of the mesh", sourceLabel, target.c_str() );
            bValid = false;
        }
        for ( const hashed_string& bone : _gaze._listEyeBone )
        {
            if ( skeleton.findBoneIndex( bone ).has_value() )
                continue;
            SW_LOG_ERROR_ID( "FacialRig.FacialRigEyeBone", "Facial rig '%#': eye bone '%#' is not in the skeleton", sourceLabel, bone.c_str() );
            bValid = false;
        }
        return bValid;
    }

    optional<uint32> FacialRig::findExpressionIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&FacialPose::_name, uint32>( _listExpression, name );
    }

    optional<uint32> FacialRig::findVisemeIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&FacialPose::_name, uint32>( _listViseme, name );
    }
} // namespace sw

namespace sw
{

    /** @brief 얼굴 리그 데이터 파일 종류와 그 공유 캐시입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_SHARED_ASSET_CACHE( FacialRig, FacialRig, FacialRig::kAssetType.withPathRule( AssetPathRule{ {}, {}, FacialRig::kExtension } ).withLoader( AssetTypeLoader::of<FacialRig>( MemoryTag::Animation ) ) );
} // namespace sw
