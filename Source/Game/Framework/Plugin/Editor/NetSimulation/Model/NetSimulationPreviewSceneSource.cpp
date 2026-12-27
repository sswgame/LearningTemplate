#include "pch.h"

#include "Game/Framework/Plugin/Editor/NetSimulation/Model/NetSimulationPreviewSceneSource.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    NetSimulationPreviewSceneSource::NetSimulationPreviewSceneSource( SceneSubsystem& sceneManager )
        : _pSceneManager{ &sceneManager }
        , _listBorrowed{}
    {
    }

    NetSimulationPreviewSceneSource::~NetSimulationPreviewSceneSource()
    {
        // 하니스가 먼저 내려가 모두 돌려받았어야 한다. 남았으면 씬 매니저에서 내린다(씬이 남아 렌더되지 않게).
        SW_ASSERT( _listBorrowed.empty() && "NetSimulationPreviewSceneSource destroyed before the harness returned its scenes" );
        for ( const BorrowedScene& borrowed : _listBorrowed )
        {
            (void)_pSceneManager->destroyPreviewScene( borrowed._pScene );
        }
    }

    Scene* NetSimulationPreviewSceneSource::acquireScene( NetPeerRole role, int32 worldIndex )
    {
        ScenePreviewPolicy policy{};
        policy._tick     = ScenePreviewTick::External; // 하니스가 고정 스텝으로 매니저를 직접 틱한다 — 씬 매니저가 한 번 더 틱하면 두 배로 간다
        policy._bPhysics = true;
        policy._bAudio   = false;
        policy._bPlay    = false; // 하니스가 세션을 만든 뒤 `beginPlay` 를 부른다
        fixed_string<constant::buffer::kMax32> name;
        formatstring( name, "%#%#", role == NetPeerRole::Server ? "NetSimulationServer" : "NetSimulationClient", worldIndex );
        Scene* pScene = _pSceneManager->createPreviewScene( name.view(), policy );
        if ( pScene == nullptr )
            return nullptr;
        _listBorrowed.push_back( BorrowedScene{ pScene, worldIndex, _pSceneManager->getPreviewSceneKey( pScene ).value() } ); // 방금 만든 미리보기 씬이라 키가 있다
        return pScene;
    }

    void NetSimulationPreviewSceneSource::releaseScene( Scene& scene )
    {
        const optional<size_t> index = VectorUtil::findIndexBy<&BorrowedScene::_pScene>( _listBorrowed, &scene );
        if ( index.has_value() == false )
        {
            SW_ASSERT( false && "NetSimulationPreviewSceneSource::releaseScene got a scene it did not lend" );
            return;
        }
        (void)_pSceneManager->destroyPreviewScene( &scene );
        VectorUtil::removeAt( _listBorrowed, *index );
    }

    optional<SceneKey> NetSimulationPreviewSceneSource::findSceneKey( int32 worldIndex ) const
    {
        const BorrowedScene* pBorrowed = VectorUtil::findBy<&BorrowedScene::_worldIndex>( _listBorrowed, worldIndex );
        if ( pBorrowed == nullptr )
            return nullopt;
        return pBorrowed->_sceneKey;
    }
} // namespace sw
