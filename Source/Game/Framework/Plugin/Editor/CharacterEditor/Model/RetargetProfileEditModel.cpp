// 리타깃 프로파일 창의 문서 Model(편집 연산 · 알림)입니다.
#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/RetargetProfileEditModel.h"

#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Content/AssetIO.h"

namespace sw::editor
{
    ToolAssetLoadResult RetargetProfileEditModel::readDocument( string_view path, RetargetProfile& outStaged, string& /*outStatus*/ ) const
    {
        // 없는 경로는 새 프로필이다 — 빈 문서로 시작하고 저장하면 파일을 만든다(스켈레톤 · 뿌리와 골반이 묶이기 전에는 저장되지 않는다).
        if ( path.empty() || AssetIO::hasAsset( AssetID{ path } ) == false )
            return ToolAssetLoadResult::Missing;
        const shared_ptr<const RetargetProfile> pLoaded = SharedAssetCache<RetargetProfile>::acquire( path ).snapshot();
        if ( pLoaded == nullptr )
            return ToolAssetLoadResult::Malformed; // 까닭은 캐시 읽기가 로그로 남겼다
        outStaged = *pLoaded;
        return ToolAssetLoadResult::Loaded;
    }

    const DocumentEditRecorder& RetargetProfileEditModel::getEditRecorder() const
    {
        SW_ASSERT( _pEditRecorder != nullptr ); // 문서 패널이 만들 때 건다(`registerDocumentEditRecorder`)
        return *_pEditRecorder;
    }

    void RetargetProfileEditModel::setSkeletonPaths( string_view sourcePath, string_view targetPath )
    {
        _profile.setSkeletonPaths( sourcePath, targetPath );
        getEditRecorder().notifyEdited( "Retarget skeletons" );
    }

    void RetargetProfileEditModel::setRootAndPelvis( const hashed_string& sourceRoot, const hashed_string& targetRoot, const hashed_string& sourcePelvis, const hashed_string& targetPelvis )
    {
        _profile.setRootAndPelvis( sourceRoot, targetRoot, sourcePelvis, targetPelvis, _profile.getTranslationMode() );
        getEditRecorder().notifyEdited( "Retarget root and pelvis" );
    }

    void RetargetProfileEditModel::setTranslationMode( RetargetTranslationMode mode )
    {
        _profile.setRootAndPelvis( _profile.getSourceRoot(), _profile.getTargetRoot(), _profile.getSourcePelvis(), _profile.getTargetPelvis(), mode );
        getEditRecorder().notifyEdited( "Retarget translation" );
    }

    void RetargetProfileEditModel::setMapSameNames( bool bMap )
    {
        _profile.setMapSameNames( bMap );
        getEditRecorder().notifyEdited( "Retarget same names" );
    }

    void RetargetProfileEditModel::setHeightRatioOverride( float32 ratio )
    {
        _profile.setHeightRatioOverride( ratio );
        getEditRecorder().notifyEdited( "Retarget height ratio" );
    }

    void RetargetProfileEditModel::setChains( vector<RetargetChain>&& listChain )
    {
        _profile.setChains( std::move( listChain ) );
        getEditRecorder().notifyEdited( "Retarget chains" );
    }

    void RetargetProfileEditModel::setTargetPose( vector<RetargetPoseBone>&& listPose )
    {
        _profile.setTargetPose( std::move( listPose ) );
        getEditRecorder().notifyEdited( "Retarget pose" );
    }

    void RetargetProfileEditModel::setBonePairs( vector<RetargetBonePair>&& listPair )
    {
        _profile.setBonePairs( std::move( listPair ) );
        getEditRecorder().notifyEdited( "Retarget bone map" );
    }
} // namespace sw::editor
