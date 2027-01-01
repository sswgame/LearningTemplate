#include "pch.h"

#include "Editor/Panels/Asset/Animation/Model/SequencerViewModel.h"

#include "Core/Log/LogOnce.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Editor/Base/Commands/Asset/EditorToolAssetCommands.h"
#include "Editor/Base/Workspace/Asset/EditorAssetType.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"

#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Gameplay/Sequencer/SequencePlayer.h"
#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"
#include "Engine/World/Object/Component/AnimatedValue.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

namespace sw::editor
{
    namespace
    {
        /** @brief 문맥 플레이어가 없을 때 미리보기가 쓰는 초당 프레임입니다(플레이어 기본값과 같다). */
        constexpr float32 kSequencerFramesPerSecond = 30.0f;

        /** @brief 에디터에서 고른 오브젝트입니다. 고른 것이 없으면 nullptr 입니다(메인 씬의 선택 — 언리얼 시퀀서도 레벨 선택의 액터를 바인딩에 더한다). */
        GameObject* findSequencerSelectedObject()
        {
            return editor::EditorFocusUtil::getMainSceneSelection().getPrimaryObject();
        }
    } // namespace

    SequencerViewModel::SequencerViewModel()
        : _document{}
        , _documentPath{}
        , _previewPlayer{ make_unique<SequencePlayer>() }
        , _preview{}
        , _listNoSlot{}
        , _contextPlayer{}
        , _currentFrame{ 0 }
    {
    }

    SequencerViewModel::~SequencerViewModel() = default;

    void SequencerViewModel::setDocumentEditRecorder( const DocumentEditRecorder& recorder )
    {
        _document.setDocumentEditRecorder( recorder );
    }

    ReadResult SequencerViewModel::loadDocument( string_view path )
    {
        const SequenceAsset previous = _document._asset; // 미리보기 구간은 앞 문서의 번호라 앞 문서로 푼다(읽기가 문서를 덮으므로 사본)
        const ReadResult    result   = _document.loadDocument( path );
        if ( result == ReadResult::Invalid )
            return result;
        _previewPlayer->stop();                              // 재생기는 앞 시퀀스의 사본을 돈다
        _preview.release( makePlaybackContext( previous ) ); // 경로는 아직 앞 문서다
        _documentPath = string{ path };
        _currentFrame = _document._asset._frameMin;
        resetContext();
        return result;
    }

    string SequencerViewModel::captureText() const
    {
        return captureAsset().toXML();
    }

    bool SequencerViewModel::applyText( string_view text )
    {
        SequenceAsset restored;
        // 읽지 못한 스냅숏으로 문서를 비우면 다음 저장이 내용을 잃는다 — 지금 문서를 그대로 둔다. 저장 검사는 편집 중 상태라 돌리지 않는다.
        if ( text.empty() == false && ReflectedXMLFile::restoreAssetFromSnapshotText( text, "<sequence undo>", restored ) == false )
        {
            SW_LOG_WARNING_ID( "SequencerPanel.SequenceUndoSnapshotCould", "Sequence undo snapshot could not be read - keeping the current sequence" );
            return false;
        }
        _document.restoreAsset( restored );
        _document._note = restored._note;
        return true;
    }

    bool SequencerViewModel::saveDocument( AssetWriter& writer ) const
    {
        return _documentPath.empty() == false && EditorToolAssetCommands::saveToolDocument( writer, captureAsset(), _documentPath );
    }

    SequenceAsset SequencerViewModel::captureAsset() const
    {
        SequenceAsset asset = _document._asset;
        asset._note         = _document._note;
        return asset;
    }

    void SequencerViewModel::seekFrame( const int32 frame )
    {
        _currentFrame = frame;
        if ( _previewPlayer->isPlaying() )
            _previewPlayer->seekToFrame( frame ); // 재생기를 두고 가면 다음 갱신이 옛 프레임으로 되돌린다
        previewCurrentFrame();
    }

    void SequencerViewModel::playPreview( const PlayDirection direction )
    {
        _previewPlayer->setAsset( _document._asset );
        _previewPlayer->setLoopMode( LoopMode::Loop );
        _previewPlayer->playFromFrame( _currentFrame, direction );
    }

    void SequencerViewModel::pausePreview()
    {
        _previewPlayer->pause();
    }

    void SequencerViewModel::stopPreview()
    {
        _previewPlayer->stop();
        _currentFrame = _document._asset._frameMin;
        previewCurrentFrame();
        _preview.release( makePlaybackContext( _document._asset ) );
    }

    void SequencerViewModel::updatePreview( const float32 deltaSeconds )
    {
        if ( _previewPlayer->isPlaying() == false )
            return;
        (void)_previewPlayer->update( deltaSeconds ); // 미리보기는 지금 프레임만 적용한다 — 이벤트를 내지 않으니 지난 구간은 쓰지 않는다
        _currentFrame = _previewPlayer->getCurrentFrame();
        applyCurrentFrame( _previewPlayer->getAsset() );
    }

    void SequencerViewModel::previewCurrentFrame()
    {
        // 미리보기는 메모(`_note`)를 읽지 않는다 — 저장 글을 짓는 `captureAsset` 의 통째 사본을 프레임마다 만들지 않는다.
        applyCurrentFrame( _document._asset );
    }

    bool SequencerViewModel::isPreviewPlaying() const
    {
        return _previewPlayer->isPlaying() && _previewPlayer->isPaused() == false;
    }

    bool SequencerViewModel::isPreviewReversed() const
    {
        return _previewPlayer->isPlaying() && _previewPlayer->isReversed();
    }

    SequencePlayerComponent* SequencerViewModel::findBindingContext() const
    {
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        if ( pManager == nullptr || _documentPath.empty() )
            return nullptr;
        // 에셋 id 는 대소문자를 가리지 않는다.
        const auto isPlayerOfDocument = [this]( const SequencePlayerComponent* pPlayer )
        { return pPlayer != nullptr && StringUtil::equals( pPlayer->getSequencePath(), _documentPath, TextCase::IgnoreCase ); };
        GameObject* const              pContextOwner = pManager->resolveGameObject( _contextPlayer );
        SequencePlayerComponent* const pContext      = pContextOwner != nullptr ? pContextOwner->getComponent<SequencePlayerComponent>() : nullptr;
        if ( isPlayerOfDocument( pContext ) )
            return pContext;
        // 고른 것이 없거나 사라졌으면 첫 것(오브젝트 id 가 가장 작은 것 — 타입 순회는 순서를 약속하지 않는다). 오브젝트 전체가 아니라 플레이어만 훑는다.
        SequencePlayerComponent* pFirst = nullptr;
        pManager->forEachComponentOfType<SequencePlayerComponent>( DevSceneIterationAccess::getKey(), [&]( SequencePlayerComponent* pPlayer )
        {
            const bool bFirst = isPlayerOfDocument( pPlayer ) && ( pFirst == nullptr || pPlayer->getOwner().getObjectID() < pFirst->getOwner().getObjectID() );
            if ( bFirst )
                pFirst = pPlayer;
        } );
        return pFirst;
    }

    SequencePlayback::Context SequencerViewModel::makePlaybackContext( const SequenceAsset& asset ) const
    {
        const SequencePlayerComponent*     pPlayer         = findBindingContext();
        const vector<SequenceBindingSlot>& listSlot        = pPlayer != nullptr ? pPlayer->getBindings() : _listNoSlot;
        const float32                      framesPerSecond = pPlayer != nullptr ? pPlayer->getFramesPerSecond() : kSequencerFramesPerSecond;
        return SequencePlayback::Context{ editor::EditorSceneUtil::getActiveObjectManager(), asset, listSlot, framesPerSecond, 1.0f }; // 미리보기는 지금 프레임만 맞춘다(속도 없음)
    }

    void SequencerViewModel::gather( SequencerSceneViewState& outState ) const
    {
        outState._boundName.clear();
        outState._contextName.clear();
        outState._selectionName.clear();
        const SequencePlayerComponent* pContext      = findBindingContext();
        const GameObject*              pContextOwner = pContext != nullptr ? &pContext->getOwner() : nullptr;
        const GameObject*              pSelected     = findSequencerSelectedObject();
        outState._bHasContext                        = pContext != nullptr ? SW_TRUE : SW_FALSE;
        outState._bHasSelection                      = pSelected != nullptr ? SW_TRUE : SW_FALSE;
        if ( pContextOwner != nullptr )
            outState._contextName = pContextOwner->getName().c_str();
        if ( pSelected != nullptr )
            outState._selectionName = pSelected->getName().c_str();

        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        if ( pContext == nullptr || pManager == nullptr )
            return;
        // 칸 표를 한 번 훑는다. 바인딩마다 `findTarget` 을 부르면 그때마다 항목 표를 훑는다(1024 × 4096). 스폰 바인딩의 이름은 창이 쓰지 않는다.
        for ( const SequenceBindingSlot& slot : pContext->getBindings() )
        {
            const GameObject* pBound = slot._object.isValid() ? pManager->resolveGameObject( slot._object ) : nullptr;
            if ( pBound != nullptr )
                outState._boundName.emplace( slot._binding, pBound->getName().c_str() );
        }
    }

    void SequencerViewModel::resetContext()
    {
        _contextPlayer                          = GameObjectHandle{};
        const SequencePlayerComponent* pContext = findBindingContext();
        if ( pContext != nullptr )
            _contextPlayer = pContext->getOwner().getHandle();
    }

    bool SequencerViewModel::bindSelection( const uint32 bindingID ) const
    {
        if ( bindingID == kSequenceNoBinding )
            return false; // 바인딩을 더하지 못했다(빈 이름) — 묶을 칸이 없다
        EditorTransaction        transaction;
        SequencePlayerComponent* pContext = findBindingContext();
        GameObject*              pTarget  = findSequencerSelectedObject();
        GameObject*              pOwner   = pContext != nullptr ? &pContext->getOwner() : nullptr;
        if ( pOwner == nullptr || pTarget == nullptr )
            return false;
        // 묶음은 씬의 데이터(플레이어의 바인딩 표)다 — 오브젝트 수정으로 되돌리기에 남긴다.
        return transaction.modify( pOwner, "Bind Sequence Object", [pContext, bindingID, pTarget]
        {
            pContext->setBinding( bindingID, pTarget->getHandle() );
            return true;
        } );
    }

    uint32 SequencerViewModel::countUnboundBindings() const
    {
        const SequenceAsset&            asset   = _document._asset;
        const SequencePlayback::Context context = makePlaybackContext( asset );
        const SequenceBindingView       view    = _preview.makeBindingView( context );
        uint32                          unbound = 0;
        for ( const SequenceBinding& binding : asset._listBinding )
        {
            const bool bSpawned = asset.findSpawnItem( binding._id ) != nullptr;
            if ( bSpawned == false && SequenceTimelineUtil::findTarget( context._pManager, view, binding._id ) == nullptr )
                ++unbound;
        }
        return unbound;
    }

    bool SequencerViewModel::readTrackValues( const SequenceKeyTrack& track, float32* pOutArrValue, const uint32 valueCapacity ) const
    {
        const SequencePlayback::Context context      = makePlaybackContext( _document._asset );
        GameObject*                     pTarget      = SequenceTimelineUtil::findTarget( context._pManager, _preview.makeBindingView( context ), track._binding );
        const uint32                    channelCount = static_cast<uint32>( track._listChannel.size() );
        float64                         arrValue[kSequenceMaxChannelCount]{};
        const bool                      bValuesRead = pOutArrValue != nullptr && valueCapacity >= channelCount && SequenceTimelineUtil::readTrackValues( pTarget, track, arrValue, kSequenceMaxChannelCount );
        if ( bValuesRead == false )
            return false;
        // 키는 float32 커브다. 에디터는 읽은 값을 키로 찍으므로 여기서 줄인다.
        for ( uint32 channelIndex = 0; channelIndex < channelCount; ++channelIndex )
        {
            pOutArrValue[channelIndex] = static_cast<float32>( arrValue[channelIndex] );
        }
        return true;
    }

    uint32 SequencerViewModel::findPropertyChannelCount( const SequenceKeyTrack& track ) const
    {
        const SequencePlayback::Context context = makePlaybackContext( _document._asset );
        GameObject*                     pTarget = SequenceTimelineUtil::findTarget( context._pManager, _preview.makeBindingView( context ), track._binding );
        Component*                      pComponent{ nullptr };
        string_view                     path;
        AnimatedValue                   value{};
        return SequenceTimelineUtil::readProperty( pTarget, track, pComponent, path, value ) ? value._channelCount : 0;
    }

    void SequencerViewModel::applyCurrentFrame( const SequenceAsset& asset )
    {
        // 구간 없는 갱신이라 이벤트를 내지 않고, 부모 컴포넌트가 없어 스폰하지 않는다. 들어간 구간은 기록하지 않으니 버린다.
        (void)_preview.apply( makePlaybackContext( asset ), SequencePlaybackStep::makeEmpty( _currentFrame ), nullptr );
    }

    EditorAssetType SequencerViewModel::getDocumentType()
    {
        return EditorAssetType{ SequenceAsset::kAssetType };
    }

    void SequenceClipTiming::captureTiming( const vector<SequenceTrackItem>& listItem, vector<SequenceClipTiming>& outListTiming )
    {
        outListTiming.clear();
        outListTiming.reserve( listItem.size() );
        for ( const SequenceTrackItem& item : listItem )
        {
            outListTiming.push_back( SequenceClipTiming{ item._start, item._end, item._type } );
        }
    }

    bool SequenceClipTiming::hasTimingChanged( const vector<SequenceClipTiming>& listTimingBefore, const vector<SequenceTrackItem>& listItem )
    {
        if ( listTimingBefore.size() != listItem.size() )
            return true;
        for ( size_t itemIndex = 0; itemIndex < listItem.size(); ++itemIndex )
        {
            const SequenceClipTiming& before = listTimingBefore[itemIndex];
            const SequenceTrackItem&  after  = listItem[itemIndex];
            const bool                bSame  = before._start == after._start && before._end == after._end && before._type == after._type;
            if ( bSame == false )
                return true;
        }
        return false;
    }
} // namespace sw::editor
