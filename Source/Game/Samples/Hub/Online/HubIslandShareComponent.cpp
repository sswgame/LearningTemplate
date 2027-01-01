#include "pch.h"

#include "Game/Samples/Hub/Online/HubIslandShareComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Feature/Online/UserContent/Runtime/UserContentClient.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/LocalPlayerNotificationUtil.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Online/Service/OnlineLimitSettings.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    void HubIslandShareReplyState::refuse( const utf8* pResultName )
    {
        _resultName   = pResultName;
        _notification = SW_LOCALIZED_MESSAGE( "HubIsland", "Refused" ).addText( "result", _resultName ).str();
    }

    NetIdempotencyKey HubIslandShareReplyState::takeUploadKey( const vector<uint8>& bytes )
    {
        if ( _uploadKey.isValid() == false || _uploadBytes != bytes )
        {
            _uploadKey   = NetIdempotencyKey::create();
            _uploadBytes = bytes;
        }
        return _uploadKey;
    }

    template <typename TReply>
    bool HubIslandShareReplyState::recordReply( const OnlineResult<TReply>& result )
    {
        const bool bUploadDone = result.isRetryable() == false && result._idempotencyKey == _uploadKey;
        if ( bUploadDone ) // 서버가 그 올리기를 끝냈다. 같은 섬을 다시 올리면 새 올리기다
        {
            _uploadKey = NetIdempotencyKey{};
            _uploadBytes.clear();
        }
        if ( result.isOk() )
        {
            _resultName = OnlineError::getName( OnlineError::kOk );
            return true;
        }
        if ( result._errorCode != OnlineError::kOk )
        {
            refuse( OnlineError::getName( result._errorCode ) );
            return false;
        }
        if constexpr ( OnlineReplyHasResult<TReply>::value )
            refuse( EnumNameCache::getEnumName( result._reply._result ) );
        return false;
    }

    void HubIslandShareReplyState::acceptUpload( const UserContentUploadReply& reply )
    {
        ++_uploadCount;
        _selectedKey  = reply._contentKey;
        _notification = SW_LOCALIZED_MESSAGE( "HubIsland", "Shared" ).str();
    }

    void HubIslandShareReplyState::acceptList( const UserContentListReply& reply )
    {
        const vector<UserContentView>& listContent = reply._listContent;
        _listedCount                               = static_cast<int32>( listContent.size() );
        if ( listContent.empty() )
        {
            _selectedKey.clear();
            _notification = SW_LOCALIZED_MESSAGE( "HubIsland", "NoneShared" ).str();
            return;
        }
        const optional<size_t> selected = VectorUtil::findIndexBy<&UserContentView::_contentKey>( listContent, _selectedKey );
        const size_t           next     = selected.has_value() ? ( *selected + 1 ) % listContent.size() : 0;
        _selectedKey                    = listContent[next]._contentKey;
        _notification                   = SW_LOCALIZED_MESSAGE( "HubIsland", "Browsed" )
                                              .addInteger( "index", static_cast<int64>( next ) + 1 )
                                              .addInteger( "count", _listedCount )
                                              .addText( "author", listContent[next]._authorName )
                                              .str();
    }

    void HubIslandShareReplyState::acceptDownload( const UserContentDownloadReply& reply )
    {
        _fetchedBytes  = reply._bytes;
        _fetchedAuthor = reply._view._authorName;
    }

    void HubIslandShareReplyState::acceptReport()
    {
        ++_reportCount;
        _notification = SW_LOCALIZED_MESSAGE( "HubIsland", "Reported" ).str();
    }

    void HubIslandShareReplyState::acceptRemove()
    {
        ++_removeCount;
        _selectedKey.clear();
        _notification = SW_LOCALIZED_MESSAGE( "HubIsland", "Removed" ).str();
    }

    void HubIslandShareReplyState::beginApply( int32 loadCount, int32 rejectCount )
    {
        _applyLoadCount   = loadCount;
        _applyRejectCount = rejectCount;
        _bApplying        = true;
    }

    void HubIslandShareReplyState::finishApply( int32 loadCount, int32 rejectCount )
    {
        if ( _bApplying == false )
            return;
        if ( rejectCount != _applyRejectCount )
            _notification = SW_LOCALIZED_MESSAGE( "HubIsland", "FetchRejected" ).str();
        else if ( loadCount != _applyLoadCount )
            _notification = SW_LOCALIZED_MESSAGE( "HubIsland", "Fetched" ).addText( "author", _fetchedAuthor ).str();
        else
            return; // 디렉터가 아직 걷지 않았다
        _bApplying = false;
    }

    void HubIslandShareReplyState::askFetchConfirm()
    {
        _notification = SW_LOCALIZED_MESSAGE( "HubIsland", "FetchConfirm" ).str();
    }

    void HubIslandShareReplyState::requireSelection()
    {
        _notification = SW_LOCALIZED_MESSAGE( "HubIsland", "BrowseFirst" ).str();
    }

    vector<uint8> HubIslandShareReplyState::takeFetchedBytes()
    {
        vector<uint8> bytes = std::move( _fetchedBytes );
        _fetchedBytes.clear();
        return bytes;
    }

    string HubIslandShareReplyState::takeNotification()
    {
        string text = std::move( _notification );
        _notification.clear();
        return text;
    }

    namespace
    {
        struct HubIslandShareComponentInternal
        {
            static constexpr const utf8* kReportReason         = "inappropriate"; ///< 신고 사유 코드. 사유를 고르는 화면이 생기면 그 값을 넘긴다
            static constexpr Duration    kNotificationDuration = Duration::fromSeconds( 3 );
            static constexpr int32       kListCount            = 20;

            static UserContentClient* findClient()
            {
                OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
                return pSession != nullptr ? pSession->find<UserContentClient>() : nullptr;
            }

            /**
             * @brief 요청을 보내고, 받아들여진 답만 @p onAccepted( 상태, 응답 ) 로 넘깁니다. 거절은 상태가 결과 이름과 알림으로 남깁니다(`recordReply`).
             * @param key 다시 보내는 요청의 멱등 키입니다. 비면 키가 필수인 메서드만 새 키를 받습니다.
             * @details 답은 @p client 가 부르므로 그 안에서 살아 있다. 상태는 약한 참조로 잡아 컴포넌트가 먼저 사라진 답을 버린다.
             */
            template <typename TKey, typename TAccepted>
            static void send( UserContentClient& client, const typename UserContentClient::MethodOf<TKey>::Request& request, const NetIdempotencyKey& key, const shared_ptr<HubIslandShareReplyState>& replyState, TAccepted onAccepted )
            {
                const weak_ptr<HubIslandShareReplyState> weak    = replyState;
                const auto                               onReply = [weak, onAccepted]( const OnlineResult<typename UserContentClient::MethodOf<TKey>::Reply>& result )
                {
                    const shared_ptr<HubIslandShareReplyState> state = weak.lock();
                    if ( state != nullptr && state->recordReply( result ) )
                        onAccepted( *state, result._reply );
                };
                (void)client.call<TKey>( request, SW_DELEGATE_LAMBDA( OnlineReplyDelegate<typename UserContentClient::MethodOf<TKey>::Reply>, onReply ), key );
            }
        };
    } // namespace

    HubIslandShareComponent::HubIslandShareComponent( GameObject& owner )
        : Component{ owner }
        , _replyState{ make_shared<HubIslandShareReplyState>() }
    {
        setCanEverTick( true );
    }

    HubIslandShareComponent::~HubIslandShareComponent() = default;

    void HubIslandShareComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        (void)_fetchConfirm.update( context.getDeltaTime() );
        Command command = Command::None;
        if ( pPawn->wasNamedButtonTriggered( _shareButton ) )
            command = Command::Share;
        else if ( pPawn->wasNamedButtonTriggered( _browseButton ) )
            command = Command::Browse;
        else if ( pPawn->wasNamedButtonTriggered( _fetchButton ) )
            command = Command::Fetch;
        else if ( pPawn->wasNamedButtonTriggered( _reportButton ) )
            command = Command::Report;
        else if ( pPawn->wasNamedButtonTriggered( _removeButton ) )
            command = Command::Remove;
        // 답은 틱 밖(세션 갱신)에서 상태에 쌓인다. 틱은 읽기만 한다
        if ( command == Command::None && _replyState->hasPending() == false )
            return;
        // 온라인 요청 · 알림 · 디렉터(다른 오브젝트) 쓰기라 틱 뒤 게임 스레드에서 한다. 버튼을 눌렀거나 답이 왔을 때만 미룬다.
        // 미룬 람다는 캡처를 받지 않으므로 누른 버튼은 멤버로 넘긴다. 답만 기다리는 틱이 아직 꺼내지 않은 버튼을 지우지 않는다.
        if ( command != Command::None )
            _pendingCommand = static_cast<uint8>( command );
        context.deferPostTickOnComponent( *this, []( HubIslandShareComponent& self, GameObjectManager& manager )
        { self.runPending( manager ); } );
    }

    void HubIslandShareComponent::runPending( GameObjectManager& manager )
    {
        const Command command = static_cast<Command>( _pendingCommand );
        _pendingCommand       = static_cast<uint8>( Command::None );

        VoxelGameModeComponent* const pDirector    = findDirector( manager );
        vector<uint8>                 fetchedBytes = _replyState->takeFetchedBytes();
        if ( pDirector != nullptr )
        {
            _replyState->finishApply( pDirector->getIslandLoadCount(), pDirector->getIslandRejectCount() );
            if ( fetchedBytes.empty() == false )
            {
                _replyState->beginApply( pDirector->getIslandLoadCount(), pDirector->getIslandRejectCount() );
                pDirector->applyIslandBytes( std::move( fetchedBytes ) ); // 디렉터가 다음 걸음에 검사해 적용하거나 버린다
                ++_fetchCount;
            }
        }
        else
        {
            _replyState->abandonApply();
        }
        if ( command != Command::None && pDirector != nullptr )
            sendRequest( command, *pDirector );
        const string notification = _replyState->takeNotification();
        if ( notification.empty() == false ) // 알림 화면이 없는 구성(서버)은 띄우지 않는다
            (void)LocalPlayerNotificationUtil::post( getOwner(), notification, HubIslandShareComponentInternal::kNotificationDuration, UINotificationType::Info );
    }

    VoxelGameModeComponent* HubIslandShareComponent::findDirector( GameObjectManager& manager ) const
    {
        GameObject* const             pDirectorObject = manager.resolveGameObject( _gameMode );
        VoxelGameModeComponent* const pDirector       = pDirectorObject != nullptr ? pDirectorObject->getComponent<VoxelGameModeComponent>() : nullptr;
        if ( pDirector == nullptr )
        {
            SW_LOG_ERROR_ID( "HubIslandShare.GameModeMissing", "섬 공유 '%#' 의 Game Mode 가 VoxelGameModeComponent 를 든 오브젝트를 가리키지 않는다", getOwnerName().c_str() );
            _replyState->refuse( OnlineError::getName( OnlineError::kUnavailable ) );
        }
        return pDirector;
    }

    void HubIslandShareComponent::sendRequest( Command command, const VoxelGameModeComponent& director )
    {
        using Internal = HubIslandShareComponentInternal;

        UserContentClient* const pClient = Internal::findClient();
        if ( pClient == nullptr )
        {
            _replyState->refuse( OnlineError::getName( OnlineError::kUnavailable ) ); // 온라인 세션이나 키트가 없다
            return;
        }
        const bool bNeedsSelection = command == Command::Fetch || command == Command::Report || command == Command::Remove;
        if ( bNeedsSelection && _replyState->getSelectedKey().empty() )
        {
            _replyState->requireSelection();
            return;
        }
        switch ( command )
        {
            case Command::None:
            {
                break;
            }
            case Command::Share:
            {
                UserContentUploadRequest request;
                request._type = _contentType;
                director.captureIsland( request._bytes );
                if ( request._bytes.size() > static_cast<size_t>( GameInstanceSubsystem::getSubsystem<OnlineSessionSubsystem>().getServiceClient().getLimits()._maxUserContentBytes ) )
                {
                    // shortcut: 요청 하나 · 레코드 하나(서버 설정 `_maxUserContentBytes`)에 드는 섬만 올린다, 바꾼 청크가 많은 섬을 올려야 하면 조각 올리기(요청 · 레코드 여럿)로 올린다
                    _replyState->refuse( EnumNameCache::getEnumName( UserContentResult::TooLarge ) );
                    break;
                }
                Internal::send<UserContentUploadMethod>( *pClient, request, _replyState->takeUploadKey( request._bytes ), _replyState, []( HubIslandShareReplyState& state, const UserContentUploadReply& reply )
                { state.acceptUpload( reply ); } );
                break;
            }
            case Command::Browse:
            {
                UserContentListRequest request;
                request._type     = _contentType;
                request._maxCount = Internal::kListCount;
                Internal::send<UserContentListMethod>( *pClient, request, NetIdempotencyKey{}, _replyState, []( HubIslandShareReplyState& state, const UserContentListReply& reply )
                { state.acceptList( reply ); } );
                break;
            }
            case Command::Fetch:
            {
                UserContentKeyRequest request;
                request._contentKey   = _replyState->getSelectedKey();
                const bool bConfirmed = _fetchConfirm.isActive() && _fetchConfirmKey == request._contentKey;
                if ( bConfirmed == false )
                {
                    _fetchConfirmKey = request._contentKey;
                    _fetchConfirm.start( _fetchConfirmWindow );
                    _replyState->askFetchConfirm();
                    break;
                }
                _fetchConfirm.clear();
                Internal::send<UserContentDownloadMethod>( *pClient, request, NetIdempotencyKey{}, _replyState, []( HubIslandShareReplyState& state, const UserContentDownloadReply& reply )
                { state.acceptDownload( reply ); } );
                break;
            }
            case Command::Report:
            {
                UserContentReportRequest request;
                request._contentKey = _replyState->getSelectedKey();
                request._reason     = Internal::kReportReason;
                Internal::send<UserContentReportMethod>( *pClient, request, NetIdempotencyKey{}, _replyState, []( HubIslandShareReplyState& state, const UserContentResultReply& /*reply*/ )
                { state.acceptReport(); } );
                break;
            }
            case Command::Remove:
            {
                UserContentKeyRequest request;
                request._contentKey = _replyState->getSelectedKey();
                Internal::send<UserContentDeleteMethod>( *pClient, request, NetIdempotencyKey{}, _replyState, []( HubIslandShareReplyState& state, const UserContentResultReply& /*reply*/ )
                { state.acceptRemove(); } );
                break;
            }
        }
    }
} // namespace sw
