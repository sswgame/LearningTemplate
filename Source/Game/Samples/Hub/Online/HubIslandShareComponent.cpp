#include "pch.h"

#include "Game/Samples/Hub/Online/HubIslandShareComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Duration.h"
#include "Core/Container/vector.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Feature/Online/UserContent/Runtime/UserContentClient.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/LocalPlayerNotificationUtil.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    /**
     * @class HubIslandShareReplyState
     * @brief 공유 요청의 답이 쌓는 상태입니다. 답(세션 갱신, 틱 밖)이 쓰고 컴포넌트가 틱 뒤에 꺼냅니다. 컴포넌트가 먼저 사라지면 답의 약한 참조가 끊깁니다.
     */
    class HubIslandShareReplyState
    {
    public:
        /** @brief 보내지 않았거나 서버가 거절한 요청의 결과 이름과 알림을 남깁니다. */
        void refuse( const utf8* pResultName )
        {
            _resultName   = pResultName;
            _notification = SW_LOCALIZED_MESSAGE( "HubIsland", "Refused" ).addText( "result", _resultName ).str();
        }

        /**
         * @brief @p bytes 를 올릴 멱등 키입니다. 답을 받지 못했거나 다시 시도할 오류로 끝난 올리기와 바이트가 같으면 그 키를 다시 냅니다.
         * @details 서버는 받아 놓고 답만 잃은 올리기를 같은 키로 가린다. 서버는 바이트를 견주지 않으므로 바이트가 다르면 새 키여야 한다.
         */
        NetIdempotencyKey takeUploadKey( const vector<uint8>& bytes )
        {
            if ( _uploadKey.isValid() == false || _uploadBytes != bytes )
            {
                _uploadKey   = NetIdempotencyKey::create();
                _uploadBytes = bytes;
            }
            return _uploadKey;
        }

        /** @brief 답의 결과 이름을 남깁니다. 공통 오류 · 업무 거절이면 알림을 남기고 false 입니다. */
        template <typename TReply>
        [[nodiscard]] bool recordReply( const OnlineResult<TReply>& result )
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
                refuse( getEnumName( result._reply._result ) );
            return false;
        }

        /** @brief 올린 섬을 고릅니다(내리기가 바로 된다). */
        void acceptUpload( const UserContentUploadReply& reply )
        {
            ++_uploadCount;
            _selectedKey  = reply._contentKey;
            _notification = SW_LOCALIZED_MESSAGE( "HubIsland", "Shared" ).str();
        }

        /** @brief 받은 목록에서 지금 고른 섬의 다음 것을 고릅니다(고른 것이 없거나 목록에서 빠졌으면 가장 최근 것). 빈 목록이면 고른 것을 지웁니다. */
        void acceptList( const UserContentListReply& reply )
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

        /** @brief 받은 섬을 쥡니다. 컴포넌트가 다음 틱 뒤에 디렉터에 넘기고, 디렉터가 적용했거나 버린 뒤에 알립니다(`finishApply`). */
        void acceptDownload( const UserContentDownloadReply& reply )
        {
            _fetchedBytes  = reply._bytes;
            _fetchedAuthor = reply._view._authorName;
        }

        /** @brief 받은 섬을 디렉터에 넘겼습니다. 디렉터의 적용 수 @p loadCount · 거절 수 @p rejectCount 가 늘 때까지 `hasPending` 이 true 입니다. */
        void beginApply( int32 loadCount, int32 rejectCount )
        {
            _applyLoadCount   = loadCount;
            _applyRejectCount = rejectCount;
            _bApplying        = true;
        }

        /** @brief 넘긴 섬을 디렉터가 적용했거나 버렸으면 그 결과의 알림을 남깁니다. */
        void finishApply( int32 loadCount, int32 rejectCount )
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

        /** @brief 넘긴 섬의 결과를 기다리지 않습니다(디렉터가 사라졌다). */
        void abandonApply() { _bApplying = false; }

        /** @brief 받기는 지금 섬을 덮으므로 한 번 더 누르라고 알립니다. */
        void askFetchConfirm() { _notification = SW_LOCALIZED_MESSAGE( "HubIsland", "FetchConfirm" ).str(); }

        void acceptReport()
        {
            ++_reportCount;
            _notification = SW_LOCALIZED_MESSAGE( "HubIsland", "Reported" ).str();
        }

        void acceptRemove()
        {
            ++_removeCount;
            _selectedKey.clear();
            _notification = SW_LOCALIZED_MESSAGE( "HubIsland", "Removed" ).str();
        }

        /** @brief 고른 섬이 없어 보내지 못한 요청의 알림을 남깁니다. */
        void requireSelection() { _notification = SW_LOCALIZED_MESSAGE( "HubIsland", "BrowseFirst" ).str(); }

        /** @brief 컴포넌트가 틱 뒤에 할 일(받은 섬 넘기기 · 넘긴 섬의 결과 보기 · 알림)이 있으면 true 입니다. */
        bool hasPending() const { return _bApplying || _fetchedBytes.empty() == false || _notification.empty() == false; }
        /** @brief 받은 섬을 꺼냅니다. 없으면 빈 바이트입니다. */
        vector<uint8> takeFetchedBytes()
        {
            vector<uint8> bytes = std::move( _fetchedBytes );
            _fetchedBytes.clear();
            return bytes;
        }
        /** @brief 띄울 알림 글을 꺼냅니다. 없으면 빈 글입니다. */
        string takeNotification()
        {
            string text = std::move( _notification );
            _notification.clear();
            return text;
        }

        const string& getSelectedKey() const { return _selectedKey; }
        const string& getResultName() const { return _resultName; }
        int32         getUploadCount() const { return _uploadCount; }
        int32         getListedCount() const { return _listedCount; }
        int32         getReportCount() const { return _reportCount; }
        int32         getRemoveCount() const { return _removeCount; }

    private:
        vector<uint8>     _fetchedBytes{};  ///< 받은 섬. 다음 틱 뒤에 디렉터에 넘긴다
        vector<uint8>     _uploadBytes{};   ///< `_uploadKey` 로 올린 섬
        string            _fetchedAuthor{}; ///< 받은 섬의 만든이 이름
        string            _selectedKey{};   ///< 고른 섬의 키. 비면 아직 고르지 않았다
        string            _notification{};  ///< 다음 틱 뒤에 띄울 알림 글. 비면 없다
        string            _resultName{};    ///< 마지막 요청의 결과 이름(`Ok` · 업무 결과 · 공통 오류). 비면 아직 없다
        NetIdempotencyKey _uploadKey{};     ///< 아직 끝났는지 모르는 올리기의 키. 비면 없다
        int32             _uploadCount{ 0 };
        int32             _listedCount{ 0 };
        int32             _reportCount{ 0 };
        int32             _removeCount{ 0 };
        int32             _applyLoadCount{ 0 };   ///< 섬을 넘길 때 디렉터의 적용 수
        int32             _applyRejectCount{ 0 }; ///< 섬을 넘길 때 디렉터의 거절 수
        bool              _bApplying{ false };    ///< 넘긴 섬의 결과를 아직 보지 못했다
    };

    namespace
    {
        struct HubIslandShareComponentInternal
        {
            static constexpr const utf8* kReportReason         = "inappropriate"; ///< 신고 사유 코드. 사유를 고르는 화면이 생기면 그 값을 넘긴다
            static constexpr Duration    kNotificationDuration = Duration::fromSeconds( 3 );
            static constexpr int32       kListCount            = 20;

            static UserContentClient* findClient()
            {
                OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                return pSession != nullptr ? pSession->find<UserContentClient>() : nullptr;
            }

            /**
             * @brief 요청을 보내고, 받아들여진 답만 @p onAccepted( 상태, 응답 ) 로 넘깁니다. 거절은 상태가 결과 이름과 알림으로 남깁니다(`recordReply`).
             * @param key 다시 보내는 요청의 멱등 키입니다. 비면 키가 필수인 메서드만 새 키를 받습니다.
             * @details 답은 @p client 가 부르므로 그 안에서 살아 있다. 상태는 약한 참조로 잡아 컴포넌트가 먼저 사라진 답을 버린다.
             */
            template <typename TMethod, typename TAccepted>
            static void send( UserContentClient& client, const typename TMethod::Request& request, const NetIdempotencyKey& key, const shared_ptr<HubIslandShareReplyState>& replyState, TAccepted onAccepted )
            {
                const weak_ptr<HubIslandShareReplyState> weak    = replyState;
                const auto                               onReply = [weak, onAccepted]( const OnlineResult<typename TMethod::Reply>& result )
                {
                    const shared_ptr<HubIslandShareReplyState> state = weak.lock();
                    if ( state != nullptr && state->recordReply( result ) )
                        onAccepted( *state, result._reply );
                };
                (void)client.call<TMethod>( request, SW_DELEGATE_LAMBDA( OnlineReplyDelegate<TMethod>, onReply ), key );
            }
        };
    } // namespace

    HubIslandShareComponent::HubIslandShareComponent( GameObject& owner )
        : Component{ owner }
        , _replyState{ make_shared<HubIslandShareReplyState>() }
        , _shareIndex{}
        , _browseIndex{}
        , _fetchIndex{}
        , _reportIndex{}
        , _removeIndex{}
    {
        setCanEverTick( true );
    }

    HubIslandShareComponent::~HubIslandShareComponent() = default;

    void HubIslandShareComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _shareIndex  = PawnComponent::findOwnerButton( *this, _shareButton );
        _browseIndex = PawnComponent::findOwnerButton( *this, _browseButton );
        _fetchIndex  = PawnComponent::findOwnerButton( *this, _fetchButton );
        _reportIndex = PawnComponent::findOwnerButton( *this, _reportButton );
        _removeIndex = PawnComponent::findOwnerButton( *this, _removeButton );
    }

    int32 HubIslandShareComponent::getUploadCount() const
    {
        return _replyState->getUploadCount();
    }

    int32 HubIslandShareComponent::getListedCount() const
    {
        return _replyState->getListedCount();
    }

    int32 HubIslandShareComponent::getReportCount() const
    {
        return _replyState->getReportCount();
    }

    int32 HubIslandShareComponent::getRemoveCount() const
    {
        return _replyState->getRemoveCount();
    }

    string HubIslandShareComponent::getLastReply() const
    {
        return _replyState->getResultName();
    }

    void HubIslandShareComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        (void)_fetchConfirm.update( context.getDeltaTime() );
        Command command = Command::None;
        if ( pPawn->wasButtonTriggered( _shareIndex ) )
            command = Command::Share;
        else if ( pPawn->wasButtonTriggered( _browseIndex ) )
            command = Command::Browse;
        else if ( pPawn->wasButtonTriggered( _fetchIndex ) )
            command = Command::Fetch;
        else if ( pPawn->wasButtonTriggered( _reportIndex ) )
            command = Command::Report;
        else if ( pPawn->wasButtonTriggered( _removeIndex ) )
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
            (void)LocalPlayerNotificationUtil::post( getOwner(), notification, HubIslandShareComponentInternal::kNotificationDuration, PlayerNotificationKind::Info );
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
                request._kind = _contentKind;
                director.captureIsland( request._bytes );
                if ( request._bytes.size() > static_cast<size_t>( UserContentProtocol::kMaxContentBytes ) )
                {
                    // shortcut: 요청 하나 · 레코드 하나(48 KiB)에 드는 섬만 올린다, 바꾼 청크가 많은 섬을 올려야 하면 조각 올리기(요청 · 레코드 여럿)로 올린다
                    _replyState->refuse( getEnumName( UserContentResult::TooLarge ) );
                    break;
                }
                Internal::send<UserContentMethod::Upload>( *pClient, request, _replyState->takeUploadKey( request._bytes ), _replyState, []( HubIslandShareReplyState& state, const UserContentUploadReply& reply )
                { state.acceptUpload( reply ); } );
                break;
            }
            case Command::Browse:
            {
                UserContentListRequest request;
                request._kind     = _contentKind;
                request._maxCount = Internal::kListCount;
                Internal::send<UserContentMethod::List>( *pClient, request, NetIdempotencyKey{}, _replyState, []( HubIslandShareReplyState& state, const UserContentListReply& reply )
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
                Internal::send<UserContentMethod::Download>( *pClient, request, NetIdempotencyKey{}, _replyState, []( HubIslandShareReplyState& state, const UserContentDownloadReply& reply )
                { state.acceptDownload( reply ); } );
                break;
            }
            case Command::Report:
            {
                UserContentReportRequest request;
                request._contentKey = _replyState->getSelectedKey();
                request._reason     = Internal::kReportReason;
                Internal::send<UserContentMethod::Report>( *pClient, request, NetIdempotencyKey{}, _replyState, []( HubIslandShareReplyState& state, const UserContentResultReply& /*reply*/ )
                { state.acceptReport(); } );
                break;
            }
            case Command::Remove:
            {
                UserContentKeyRequest request;
                request._contentKey = _replyState->getSelectedKey();
                Internal::send<UserContentMethod::Delete>( *pClient, request, NetIdempotencyKey{}, _replyState, []( HubIslandShareReplyState& state, const UserContentResultReply& /*reply*/ )
                { state.acceptRemove(); } );
                break;
            }
        }
    }
} // namespace sw
