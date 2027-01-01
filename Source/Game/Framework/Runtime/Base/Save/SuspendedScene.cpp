#include "pch.h"

#include "Game/Framework/Runtime/Base/Save/SuspendedScene.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Scene/Scene.h"

#include "Game/Framework/Runtime/Base/Save/GameStateSnapshot.h"
#include "Game/Framework/Runtime/Base/Save/IGameStateHost.h"
#include "Game/Framework/Runtime/Base/Save/SaveEnvelope.h"

namespace sw
{
    bool SuspendedScene::capture( IGameStateHost& host, const Scene& scene, float64 playTime, SaveBody* pOutSaveBody )
    {
        _scenePath    = scene.getSourcePath();
        _bServerWorld = scene.getObjectManager()->getSubsystem<SceneNetContextSubsystem>().isServerWorld() ? SW_TRUE : SW_FALSE;
        if ( host.captureSuspendedScene( _snapshot, pOutSaveBody ) == false )
            return false;
        if ( pOutSaveBody != nullptr )
            _saveSnapshot = GameStateSnapshot::wrapSaveEnvelope( playTime, vector<uint8>{}, vector<uint8>{}, *pOutSaveBody )._bytes;
        return true;
    }

    void SuspendedScene::beginRestore( IGameStateHost& host ) const
    {
        if ( _snapshot.empty() )
            host.beginRestore( SerializePurpose::SaveGame, _saveSnapshot );
        else
            host.beginRestore( SerializePurpose::Snapshot, _snapshot );
    }

    void SuspendedScene::applyServerWorld( const Scene& scene ) const
    {
        if ( _bServerWorld == SW_TRUE )
            scene.getObjectManager()->getSubsystem<SceneNetContextSubsystem>().markServerWorld();
    }

    SuspendedScene SuspendedScene::makeSaved() const
    {
        SuspendedScene saved;
        saved._scenePath    = _scenePath;
        saved._saveSnapshot = _saveSnapshot;
        saved._bServerWorld = _bServerWorld;
        return saved;
    }

    void SuspendedScene::serializeSaved( StateIO& io )
    {
        serializeScenePath( io, _scenePath );
        if ( io.isWriting() )
        {
            io.getArchive().writeSection( _saveSnapshot.data(), _saveSnapshot.size() );
            return;
        }
        if ( io.validate( io.getArchive().readSection( _saveSnapshot ) && _saveSnapshot.empty() == false ) )
            io.validate( GameStateSnapshot::upgradeEnvelope( _saveSnapshot ) ); // 실패 까닭은 판 올림이 남겼다
    }

    void SuspendedScene::serializeScenePath( StateIO& io, string& inoutScenePath )
    {
        string reference = io.isWriting() ? AssetIndex::makeIndexedReferenceText( inoutScenePath ) : string{};
        io.value( reference );
        if ( io.isWriting() || io.isOk() == false )
            return;
        expected<AssetReferenceTarget> scene = AssetIndex::readReferenceText( reference );
        if ( io.validate( scene.has_value() && scene->_path.empty() == false ) )
            inoutScenePath = std::move( scene->_path );
    }
} // namespace sw
