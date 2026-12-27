#include "pch.h"

#include "Editor/Panels/Asset/Animation/Model/SequencerViewModel.h"

#include "Core/String/StringUtil.h"

#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"

#include "Editor/Common/Commands/Asset/EditorToolAssetCommands.h"
#include "Editor/Common/Commands/Scene/EditorViewportPreview.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"

#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"
#include "Engine/World/Object/Component/AnimatedValue.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

namespace sw::editor
{
    namespace
    {
        struct SequencerViewModelInternal
        {
            /** @brief 문맥 플레이어가 없을 때 미리보기가 쓰는 초당 프레임입니다(플레이어 기본값과 같다). */
            static constexpr float32 kDefaultFramesPerSecond = 30.0f;

            /** @brief 에디터에서 고른 오브젝트입니다. 고른 것이 없으면 nullptr 입니다(메인 씬의 선택 — 언리얼 시퀀서도 레벨 선택의 액터를 바인딩에 더한다). */
            static GameObject* findSelectedObject() { return editor::EditorFocusUtil::getMainSceneSelection().getPrimaryObject(); }
        };
    } // namespace

    SequencerViewModel::SequencerViewModel()
        : _preview{}
        , _listPreviewSpawn{}
        , _listNoSlot{}
        , _contextPlayer{}
    {
    }

    SequencerViewModel::~SequencerViewModel() = default;

    SequencePlayerComponent* SequencerViewModel::findBindingContext( string_view documentPath ) const
    {
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        if ( pManager == nullptr || documentPath.empty() )
            return nullptr;
        // 에셋 id 는 대소문자를 가리지 않는다.
        const auto isPlayerOfDocument = [documentPath]( const SequencePlayerComponent* pPlayer )
        { return pPlayer != nullptr && StringUtil::equals( pPlayer->getSequencePath(), documentPath, TextCase::IgnoreCase ); };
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

    SequenceBindingView SequencerViewModel::makeBindingView( const SequenceAsset& asset, const SequencePlayerComponent* pContext ) const
    {
        SequenceBindingView view;
        view._pAsset       = &asset;
        view._pListSlot    = pContext != nullptr ? &pContext->getBindings() : &_listNoSlot;
        view._pListSpawned = &_listPreviewSpawn;
        return view;
    }

    void SequencerViewModel::gather( string_view documentPath, SequencerSceneViewState& outState ) const
    {
        outState._boundName.clear();
        outState._contextName.clear();
        outState._selectionName.clear();
        const SequencePlayerComponent* pContext      = findBindingContext( documentPath );
        const GameObject*              pContextOwner = pContext != nullptr ? &pContext->getOwner() : nullptr;
        const GameObject*              pSelected     = SequencerViewModelInternal::findSelectedObject();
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

    void SequencerViewModel::resetContext( string_view documentPath )
    {
        _contextPlayer                          = GameObjectHandle{};
        const SequencePlayerComponent* pContext = findBindingContext( documentPath );
        if ( pContext != nullptr )
            _contextPlayer = pContext->getOwner().getHandle();
    }

    bool SequencerViewModel::bindSelection( string_view documentPath, const uint32 bindingID ) const
    {
        if ( bindingID == kSequenceNoBinding )
            return false;                     // 바인딩을 더하지 못했다(빈 이름) — 묶을 칸이 없다
        EditorTransaction        transaction; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
        SequencePlayerComponent* pContext = findBindingContext( documentPath );
        GameObject*              pTarget  = SequencerViewModelInternal::findSelectedObject();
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

    uint32 SequencerViewModel::countUnboundBindings( const SequenceAsset& asset, string_view documentPath ) const
    {
        const SequenceBindingView view     = makeBindingView( asset, findBindingContext( documentPath ) );
        GameObjectManager*        pManager = editor::EditorSceneUtil::getActiveObjectManager();
        uint32                    unbound  = 0;
        for ( const SequenceBinding& binding : asset._listBinding )
        {
            const bool bSpawned = asset.findSpawnItem( binding._id ) != nullptr;
            if ( bSpawned == false && SequenceTimelineUtil::findTarget( pManager, view, binding._id ) == nullptr )
                ++unbound;
        }
        return unbound;
    }

    bool SequencerViewModel::readTrackValues( const SequenceAsset& asset, string_view documentPath, const SequenceKeyTrack& track, float32* pOutArrValue, const uint32 valueCapacity ) const
    {
        GameObject*  pTarget      = SequenceTimelineUtil::findTarget( editor::EditorSceneUtil::getActiveObjectManager(), makeBindingView( asset, findBindingContext( documentPath ) ), track._binding );
        const uint32 channelCount = static_cast<uint32>( track._listChannel.size() );
        float64      arrValue[kSequenceMaxChannelCount]{};
        const bool   bValuesRead = pOutArrValue != nullptr && valueCapacity >= channelCount && SequenceTimelineUtil::readTrackValues( pTarget, track, arrValue, kSequenceMaxChannelCount );
        if ( bValuesRead == false )
            return false;
        // 키는 float32 커브다. 에디터는 읽은 값을 키로 찍으므로 여기서 줄인다.
        for ( uint32 channelIndex = 0; channelIndex < channelCount; ++channelIndex )
        {
            pOutArrValue[channelIndex] = static_cast<float32>( arrValue[channelIndex] );
        }
        return true;
    }

    uint32 SequencerViewModel::findPropertyChannelCount( const SequenceAsset& asset, string_view documentPath, const SequenceKeyTrack& track ) const
    {
        GameObject*   pTarget = SequenceTimelineUtil::findTarget( editor::EditorSceneUtil::getActiveObjectManager(), makeBindingView( asset, findBindingContext( documentPath ) ), track._binding );
        Component*    pComponent{ nullptr };
        string_view   path;
        AnimatedValue value{};
        return SequenceTimelineUtil::readProperty( pTarget, track, pComponent, path, value ) ? value._channelCount : 0;
    }

    void SequencerViewModel::applyPreviewFrame( const SequenceAsset& asset, string_view documentPath, const int32 frame )
    {
        const SequencePlayerComponent* pContext = findBindingContext( documentPath );
        const float32                  fps      = pContext != nullptr ? pContext->getFramesPerSecond() : SequencerViewModelInternal::kDefaultFramesPerSecond;
        EditorViewportPreview::applySequenceFrame( asset, makeBindingView( asset, pContext ), frame, fps, _preview );
    }

    void SequencerViewModel::releasePreview( const SequenceAsset& asset, string_view documentPath )
    {
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        SequenceTimelineUtil::releaseSpans( pManager, asset, makeBindingView( asset, findBindingContext( documentPath ) ), SequencerViewModelInternal::kDefaultFramesPerSecond, 1.0f,
                                            _preview._listSpan ); // 미리보기는 속도가 없다(`EditorViewportPreview::applySequenceFrame` 과 같다)
        _preview._cameraCut.reset();
    }

    EditorAssetType SequencerViewModel::getDocumentType()
    {
        return EditorAssetType{ SequenceAsset::kAssetType };
    }

    bool SequencerViewModel::saveSequence( AssetWriter& writer, const SequenceAsset& asset, string_view path )
    {
        return EditorToolAssetCommands::saveToolDocument( writer, asset, path );
    }

    void SequenceClipTiming::captureTiming( const vector<SequenceTrackItem>& listItem, vector<SequenceClipTiming>& outListTiming )
    {
        outListTiming.clear();
        outListTiming.reserve( listItem.size() );
        for ( const SequenceTrackItem& item : listItem )
        {
            outListTiming.push_back( SequenceClipTiming{ item._start, item._end, item._kind } );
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
            const bool                bSame  = before._start == after._start && before._end == after._end && before._kind == after._kind;
            if ( bSame == false )
                return true;
        }
        return false;
    }
} // namespace sw::editor
