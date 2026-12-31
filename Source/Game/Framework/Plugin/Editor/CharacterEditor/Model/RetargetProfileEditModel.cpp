// 리타깃 프로파일 창의 문서 Model(편집 연산 · 알림)입니다.
#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/RetargetProfileEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Text/Localization/LocalizedText.h"

namespace sw::editor
{
    expected<ReadResult, string> RetargetProfileEditModel::readDocument( string_view path, RetargetProfile& outStaged, string& outStatus ) const
    {
        // 없는 경로는 새 프로필이다 — 빈 문서로 시작하고 저장하면 파일을 만든다(스켈레톤 · 뿌리와 골반이 묶이기 전에는 저장되지 않는다).
        if ( path.empty() || AssetIO::hasAsset( AssetID{ path } ) == false )
        {
            outStatus = SW_LOCKEY( "EdPlugin", "RetargetNewProfile" );
            return ReadResult::Missing;
        }
        const shared_ptr<const RetargetProfile> pLoaded = SharedAssetCache<RetargetProfile>::load( path ).snapshot();
        if ( pLoaded == nullptr )
            return unexpected( SW_LOCKEY( "EdPlugin", "RetargetUnreadable" ) ); // 까닭은 캐시 읽기가 로그로 남겼다
        outStaged = *pLoaded;
        outStatus = SW_LOCKEY( "EdPlugin", "RetargetLoaded" );
        return ReadResult::Read;
    }

    void RetargetProfileEditModel::applyDocument( string_view /*path*/, RetargetProfile&& staged, ReadResult /*result*/ ) noexcept
    {
        _profile = std::move( staged );
        ++_loadCount;
    }

    bool RetargetProfileEditModel::applyText( string_view text )
    {
        RetargetProfile restored;
        if ( restored.restoreFromSnapshotText( text, "retarget undo" ) == false )
        {
            _status = SW_LOCKEY( "EdPlugin", "RetargetUndoStepUnreadable" );
            return false;
        }
        restored.setBaseID( _profile.getBaseID() ); // 되돌리기 글은 펼친 한 벌이다 — 문서의 부모는 그대로 둬야 저장이 차이로 쓴다
        _profile = std::move( restored );
        ++_loadCount;
        return true;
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

    vector<hashed_string> RetargetProfileEditModel::parseNames( string_view text )
    {
        vector<hashed_string> listName;
        StringUtil::forEachToken( text, ", ", [&listName]( string_view token )
        {
            if ( token.empty() == false )
                listName.push_back( hashed_string( token ) );
        } );
        return listName;
    }

    string RetargetProfileEditModel::joinNames( const vector<hashed_string>& listName )
    {
        string text;
        StringUtil::appendJoined( text, listName, ", ", []( const hashed_string& name )
        { return name.c_str(); } );
        return text;
    }

    bool RetargetProfileEditModel::canAddChain( const vector<RetargetChain>& listChain, const hashed_string& name )
    {
        return name.empty() == false && VectorUtil::containsBy<&RetargetChain::_name>( listChain, name ) == false;
    }

    optional<RetargetChain> RetargetProfileEditModel::makeChain( const vector<RetargetChain>& listChain, string_view name, string_view sourceText, string_view targetText )
    {
        RetargetChain chain{};
        chain._name           = hashed_string( name );
        chain._listSourceBone = parseNames( sourceText );
        chain._listTargetBone = parseNames( targetText );
        const bool bHasBones  = chain._listSourceBone.empty() == false && chain._listTargetBone.empty() == false;
        if ( canAddChain( listChain, chain._name ) == false || bHasBones == false )
            return nullopt;
        return chain;
    }

    bool RetargetProfileEditModel::renameChain( vector<RetargetChain>& inoutListChain, size_t chainIndex, const hashed_string& name )
    {
        if ( chainIndex >= inoutListChain.size() || canAddChain( inoutListChain, name ) == false )
            return false;
        inoutListChain[chainIndex]._name = name;
        return true;
    }

    bool RetargetProfileEditModel::canAddPoseBone( const vector<RetargetPoseBone>& listPose, const hashed_string& bone )
    {
        return bone.empty() == false && VectorUtil::containsBy<&RetargetPoseBone::_bone>( listPose, bone ) == false;
    }

    bool RetargetProfileEditModel::canAddBonePair( const vector<RetargetBonePair>& listPair, const hashed_string& source, const hashed_string& target )
    {
        return source.empty() == false && target.empty() == false && VectorUtil::containsBy<&RetargetBonePair::_target>( listPair, target ) == false;
    }
} // namespace sw::editor
