#include "pch.h"

#include "Editor/Panels/Asset/Animation/Model/SequenceDebuggerViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Gameplay/Sequencer/SequencePlaybackHistory.h"
#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Gameplay/Sequencer/SequenceDiagnosticRegistry.h"
#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"
#include "Engine/Gameplay/Sequencer/SequenceTimelineUtil.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

namespace sw::editor
{
    namespace
    {
        struct SequenceDebuggerViewModelInternal
        {
            /** @brief 활성 씬의 시퀀스 플레이어를 모두 채웁니다(플레이 중이면 플레이 월드). */
            static void collectPlayers( vector<SequencePlayerComponent*>& outListPlayer )
            {
                outListPlayer.clear();
                GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
                if ( pManager == nullptr )
                    return;
                pManager->forEachComponentOfType<SequencePlayerComponent>( DevSceneIterationAccess::getKey(), [&outListPlayer]( SequencePlayerComponent* pPlayer )
                {
                    outListPlayer.push_back( pPlayer );
                } );
                VectorUtil::removeIf( outListPlayer, []( const SequencePlayerComponent* pPlayer )
                { return pPlayer->getOwner().getComponent<SequencePlayerComponent>() != pPlayer; } ); // 오브젝트마다 하나 — 고른 것은 오브젝트 핸들이다
                VectorUtil::sort( outListPlayer, []( const SequencePlayerComponent* pLeft, const SequencePlayerComponent* pRight )
                { return pLeft->getOwner().getObjectID() < pRight->getOwner().getObjectID(); } );
            }
        };
    } // namespace

    SequenceDebuggerViewModel::SequenceDebuggerViewModel()
        : _listProvider{}
        , _mapBoundHandle{}
        , _watched{}
    {
    }

    void SequenceDebuggerViewModel::gather( State& outState )
    {
        using Internal = SequenceDebuggerViewModelInternal;
        outState._listPlayer.clear();
        outState._listActiveItem.clear();
        outState._listBinding.clear();
        outState._listHistory.clear();
        outState._listProvider.clear();
        outState._watchedName  = "-";
        outState._watchedIndex = 0;
        outState._bHasWatched  = SW_FALSE;

        vector<SequencePlayerComponent*> listPlayer;
        Internal::collectPlayers( listPlayer );
        if ( listPlayer.empty() )
            return;
        // 고른 플레이어가 없거나 사라졌으면 첫 플레이어를 본다.
        uint32 watchedIndex = 0;
        for ( uint32 index = 0; index < static_cast<uint32>( listPlayer.size() ); ++index )
        {
            const GameObject& owner = listPlayer[index]->getOwner();
            State::PlayerRow& row   = outState._listPlayer.emplace_back();
            row._name               = owner.getName().c_str();
            row._handle             = owner.getHandle();
            row._objectID           = static_cast<uint32>( owner.getObjectID() );
            if ( row._handle == _watched )
                watchedIndex = index;
        }
        const SequencePlayerComponent& player = *listPlayer[watchedIndex];
        const SequenceAsset&           asset  = player.getAsset();
        outState._watchedIndex                = watchedIndex;
        outState._watchedName                 = outState._listPlayer[watchedIndex]._name;
        outState._bHasWatched                 = SW_TRUE;
        outState._bPlaying                    = player.isPlaying() ? SW_TRUE : SW_FALSE;
        outState._currentFrame                = player.getCurrentFrame();
        outState._frameMin                    = asset._frameMin;
        outState._frameMax                    = asset._frameMax;

        vector<const SequenceTrackItem*> listActive;
        asset.collectActiveItems( player.getCurrentFrame(), listActive );
        for ( const SequenceTrackItem* pItem : listActive )
        {
            const SequenceBinding*                  pBinding = asset.findBinding( pItem->_binding );
            fixed_string<constant::buffer::kMax256> text;
            formatstring( text, "%# (%#) %#..%#", pItem->_name, pBinding != nullptr ? pBinding->_name.c_str() : "-", pItem->_start, pItem->_end );
            outState._listActiveItem.emplace_back( text.c_str() );
        }

        // 바인딩마다 `findBoundObject` · `findSpawnItem` 을 부르면 그때마다 항목 표를 훑는다 — 표를 한 번씩만 만든다.
        player.makeBindingView().collectHandles( _mapBoundHandle );
        unordered_set<uint32> uniqueSpawnBinding;
        for ( const SequenceTrackItem& item : asset._listItem )
        {
            const SequenceItemTypeInfo* pInfo = SequenceAsset::findItemTypeInfo( item._type );
            if ( pInfo != nullptr && pInfo->_bSpawns )
                uniqueSpawnBinding.insert( item._binding );
        }
        GameObjectManager* const pManager = editor::EditorSceneUtil::getActiveObjectManager(); // 플레이어를 모은 매니저다(여기 왔으면 있다)
        for ( const SequenceBinding& binding : asset._listBinding )
        {
            State::BindingRow& row          = outState._listBinding.emplace_back();
            row._id                         = binding._id;
            row._name                       = binding._name.c_str();
            const auto              itBound = _mapBoundHandle.find( binding._id );
            const GameObject* const pBound  = itBound != _mapBoundHandle.end() && itBound->second.isValid() ? pManager->resolveGameObject( itBound->second ) : nullptr;
            if ( pBound != nullptr )
            {
                row._state      = SequenceDebuggerBindingState::Bound;
                row._objectName = pBound->getName().c_str();
            }
            else
            {
                row._state = uniqueSpawnBinding.count( binding._id ) != 0 ? SequenceDebuggerBindingState::NotSpawnedYet : SequenceDebuggerBindingState::Unbound;
            }
        }

        // 최근 줄이 앞이다.
        const SequencePlaybackHistory history = SequencePlaybackHistory::makeCopyOf( player );
        for ( uint32 index = history.getCount(); index > 0; --index )
        {
            const SequencePlaybackHistory::HistoryEntry& entry = history.getEntry( index - 1 );
            State::HistoryRow&                           row   = outState._listHistory.emplace_back();
            row._frame                                         = entry._frame;
            row._pTypeLabel                                    = LocalizedText::findEnum( entry._type );
            row._what                                          = entry._name.c_str();
            if ( entry._type == SequenceHistoryType::CameraSignal )
            {
                row._what += " - ";
                row._what += LocalizedText::findEnum( static_cast<SequenceCameraSignalType>( entry._detail ) );
            }
        }

        // 키트의 해석 — 그 키트 모듈이 올라와 있을 때만 제공자가 목록에 있다.
        SequenceDiagnosticRegistry::collectProviders( _listProvider );
        string text;
        for ( const SequenceDiagnosticRegistration* pProvider : _listProvider )
        {
            text.clear();
            if ( pProvider->_pDescribe( player, text ) == false )
                continue;
            State::ProviderRow& row = outState._listProvider.emplace_back();
            row._name               = pProvider->_pName;
            row._text               = text;
        }
    }
} // namespace sw::editor
