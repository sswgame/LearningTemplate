#include "pch.h"

#include "Editor/Common/Commands/Scene/EditorBakeSession.h"

#include "Core/String/StringUtil.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"

#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneDocument.h"
#include "Engine/Scene/SceneSubsystem.h"

namespace sw::editor
{
    EditorBakeSession::EditorBakeSession()
        : _sceneGeneration{ 0 }
        , _finishedRunSceneGeneration{ 0 }
        , _heldEditCount{ 0 }
        , _finishedRunCount{ 0 }
        , _hold{}
        , _bRunning{ SW_FALSE }
    {
    }

    EditorBakeSession::~EditorBakeSession() = default; // 돌던 중이면 `_hold` 가 사라지며 막기를 푼다

    void EditorBakeSession::begin( const EditorPlaySessionWriteKey& key, uint64 sceneGeneration )
    {
        _sceneGeneration = sceneGeneration;
        _heldEditCount   = EditorPlaySessionSubsystem::getHeldSceneEditCount();
        _bRunning        = SW_TRUE;
        _hold            = EditorPlaySessionSubsystem::holdSceneEdits( key );
    }

    void EditorBakeSession::end()
    {
        _bRunning = SW_FALSE;
        if ( _finishedRunSceneGeneration != _sceneGeneration )
        {
            _finishedRunSceneGeneration = _sceneGeneration;
            _finishedRunCount           = 0;
        }
        ++_finishedRunCount;
        _hold.release();
    }

    const utf8* EditorBakeSession::findStopReason() const
    {
        const SceneSubsystem* pSceneManager = editor::findSubsystem<SceneSubsystem>();
        const Scene*          pScene        = editor::getActiveScene();
        const bool            bSceneGone    = pSceneManager == nullptr || pScene == nullptr || pSceneManager->getSceneGeneration() != _sceneGeneration;
        if ( bSceneGone )
            return "the active scene changed during the bake";
        if ( EditorPlaySessionSubsystem::isStopped() == false )
            return "play started during the bake";
        if ( EditorPlaySessionSubsystem::getHeldSceneEditCount() != _heldEditCount )
            return "the scene was edited during the bake";
        return nullptr;
    }

    string makeSceneBakeAssetPath( string_view sceneAssetID, string_view ownerName, string_view extension )
    {
        // 씬 저작본의 접미사를 떼고 오브젝트 이름을 붙인다.
        const string_view stem = SceneDocument::kAssetType.findStem( sceneAssetID, { AssetSuffixRole::CookSource } );
        if ( ownerName.empty() || stem.empty() )
            return {};
        string path{ stem };
        string name = StringUtil::toLower( ownerName );
        for ( utf8& character : name )
        {
            const bool bAllowed = ( 'a' <= character && character <= 'z' ) || ( '0' <= character && character <= '9' );
            if ( bAllowed == false )
                character = '_';
        }
        path += '.';
        path += name;
        path += extension;
        return path;
    }
} // namespace sw::editor
