#include "pch.h"

#include "Engine/World/Scene/GameObjectReference.h"

#include "Core/File/FileUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    bool GameObjectReference::tryMakeReference( Scene& scene, uint64 objectID, GameObjectReference& outReference )
    {
        outReference = GameObjectReference{};
        if ( scene.getSourcePath().empty() )
            return false; // 참조를 만들 수 없는 씬의 오브젝트에는 파일 id 도 새로 주지 않는다
        optional<GameObjectReference> reference = makeFileReference( scene, scene.getOrAssignFileID( objectID ) );
        if ( reference.has_value() == false )
            return false;
        outReference = std::move( *reference );
        return true;
    }

    optional<GameObjectReference> GameObjectReference::makeFileReference( const Scene& scene, uint64 fileID )
    {
        GameObjectReference reference;
        if ( fileID == 0 || scene.getSourcePath().empty() )
            return nullopt;
        if ( reference._targetScene.assign( scene.getSourcePath() ) == false )
            return nullopt; // 씬 파일 이름이 아니다 — 이유는 `assign` 이 남겼다
        reference._fileID = fileID;
        return reference;
    }

    bool GameObjectReference::isReferenceTypeName( const hashed_string& typeName )
    {
        static const hashed_string s_referenceType( "GameObjectReference" );
        return typeName == s_referenceType;
    }

    GameObjectResolveResult GameObjectReference::resolve( const SceneSubsystem& sceneManager, const GameObjectReference& reference, uint64& outObjectID )
    {
        outObjectID = 0;
        if ( reference.isSet() == false )
            return GameObjectResolveResult::Unset;
        for ( const unique_ptr<Scene>& scene : sceneManager.getLoadedScenes() )
        {
            if ( scene == nullptr || reference.isTargetScene( *scene ) == false )
                continue;
            return resolveInScene( *scene, reference, outObjectID );
        }
        return GameObjectResolveResult::SceneNotLoaded;
    }

    GameObjectResolveResult GameObjectReference::resolveInScene( const Scene& scene, const GameObjectReference& reference, uint64& outObjectID )
    {
        outObjectID = 0;
        if ( reference.isSet() == false )
            return GameObjectResolveResult::Unset;
        if ( reference.isTargetScene( scene ) == false )
            return GameObjectResolveResult::SceneNotLoaded;
        outObjectID = scene.findObjectIDByFileID( reference._fileID );
        if ( outObjectID != 0 )
            return GameObjectResolveResult::Resolved;
        return scene.isFileIDHeld( reference._fileID ) ? GameObjectResolveResult::ObjectNotLoaded : GameObjectResolveResult::ObjectMissing;
    }

    bool GameObjectReference::isTargetScene( const Scene& scene ) const
    {
        const string& path = scene.getSourcePath();
        if ( path.empty() || _targetScene.empty() )
            return false;
        if ( _targetScene.getGUID().has_value() )
            return AssetIndex::resolveGUID( path ) == _targetScene.getGUID();
        return PathUtil::isSameAssetID( path, _targetScene.path() ); // 씬 경로는 에셋 id 다
    }
} // namespace sw
