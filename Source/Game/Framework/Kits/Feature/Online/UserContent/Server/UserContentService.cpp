#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/UserContent/Server/UserContentService.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/SecureRandom.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Kits/Feature/Online/UserContent/Server/UserContentStoreLogic.h"
#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDirectory.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    namespace
    {
        /** @brief 올린 계정의 서버 전체 올리기 창 `usercontent/upload/<계정 16진>` 입니다(휘발 저장소). 값은 창 안에서 센 수다. */
        struct UserContentUploadWindowKeyLayout
        {
            static constexpr const utf8* kLayout = "usercontent/upload/%x";
        };
        /** @brief 신고한 계정의 서버 전체 신고 창 `usercontent/report/<계정 16진>` 입니다(휘발 저장소). */
        struct UserContentReportWindowKeyLayout
        {
            static constexpr const utf8* kLayout = "usercontent/report/%x";
        };
        using UserContentUploadWindowKey = ServiceKey<UserContentUploadWindowKeyLayout>;
        using UserContentReportWindowKey = ServiceKey<UserContentReportWindowKeyLayout>;

        /** @brief 메서드마다의 저장 함수입니다. 오버로드라 표에 메서드를 더하고 줄을 빠뜨리면 컴파일되지 않습니다. */
        struct UserContentStoreJobs
        {
            static UserContentServiceResult run( UserContentMethod::Upload, IServiceStoreConnection& connection, const UserContentUploadRequest& request, const UserContentCallInput& input,
                                                 UserContentUploadReply& outReply )
            {
                return UserContentStoreLogic::upload( connection, request, input, outReply );
            }

            static UserContentServiceResult run( UserContentMethod::List, IServiceStoreConnection& connection, const UserContentListRequest& request, const UserContentCallInput& input,
                                                 UserContentListReply& outReply )
            {
                return UserContentStoreLogic::list( connection, request, input, outReply );
            }

            static UserContentServiceResult run( UserContentMethod::Download, IServiceStoreConnection& connection, const UserContentKeyRequest& request, const UserContentCallInput& input,
                                                 UserContentDownloadReply& outReply )
            {
                return UserContentStoreLogic::download( connection, request._contentKey, input, outReply );
            }

            static UserContentServiceResult run( UserContentMethod::Report, IServiceStoreConnection& connection, const UserContentReportRequest& request, const UserContentCallInput& input,
                                                 UserContentResultReply& /*outReply*/ )
            {
                return UserContentStoreLogic::report( connection, request, input );
            }

            static UserContentServiceResult run( UserContentMethod::Delete, IServiceStoreConnection& connection, const UserContentKeyRequest& request, const UserContentCallInput& input,
                                                 UserContentResultReply& /*outReply*/ )
            {
                return UserContentStoreLogic::deleteContent( connection, input._accountID, request._contentKey );
            }
        };
    } // namespace

    UserContentService::UserContentService()
        : _config{}
        , _pDirectory{ nullptr }
        , _rateWindow{}
        , _uniqueSetWindowCall{}
    {
    }

    UserContentService::~UserContentService()
    {
        SW_ASSERT( _calls.isEmpty() );
    }

    bool UserContentService::initialize( ServiceStore& store, const UserContentKitConfig& config, const IAccountDirectory* pDirectory, MetricRegistry& metricRegistry )
    {
        if ( ConfigRangeUtil::validateRanges( config, "UserContentService (userContent kit)" ) == false )
            return false;
        const bool bWindowsValid = config.getUploadLimit().isValid() && config.getReportLimit().isValid();
        if ( config._listKind.empty() || bWindowsValid == false )
        {
            SW_LOG_ERROR_ID( "UserContentService.SettingsMissing", "UserContentService: 받을 종류(_listKind)가 하나 이상이고 올리기 · 신고 창(_uploadSpan %# ms · _reportSpan %# ms)이 0 보다 커야 한다",
                             config._uploadSpan.toMilliseconds(), config._reportSpan.toMilliseconds() );
            return false;
        }
        for ( const string& kind : config._listKind )
        {
            const bool bKindValid = kind.size() <= static_cast<size_t>( UserContentProtocol::kMaxKindSize ) && ServiceKeySegment::tryMake( kind ).has_value();
            if ( bKindValid == false )
            {
                SW_LOG_ERROR_ID( "UserContentService.KindInvalid", "UserContentService: 종류 '%#' 는 [0-9a-z_-] 1..%# 글자여야 한다(저장소 키의 첫 칸이다)", kind, UserContentProtocol::kMaxKindSize );
                return false;
            }
        }
        if ( VectorUtil::contains( config._listHiddenAuthorSanction, ServiceSanctionKind::Count ) )
        {
            SW_LOG_ERROR_ID( "UserContentService.SanctionInvalid", "UserContentService: _listHiddenAuthorSanction 의 Count 는 제재 종류가 아니다" );
            return false;
        }
        _store.linkStore( &store );
        _config     = config;
        _pDirectory = pDirectory;
        initializeCalls( metricRegistry, OnlineServerKitName::kUserContent, true );
        return true;
    }

    void UserContentService::attachCache( CacheStoreRouter& router )
    {
        _rateWindow.initialize( router );
    }

    void UserContentService::shutdown()
    {
        // 창 셈의 답은 라우터의 `poll` 만 가져오므로 기다리지 않는다. 창을 떼면 그 답은 오지 않으니 기다리던 호출을 여기서 끝낸다.
        _rateWindow.shutdown();
        const unordered_set<uint64> uniqueSetWaiting = std::move( _uniqueSetWindowCall );
        _uniqueSetWindowCall.clear();
        for ( const uint64 callID : uniqueSetWaiting )
        {
            (void)failCall( callID, OnlineError::kUnavailable );
        }
        _store.flushUntilIdle( [this]()
        { return isIdle(); } );
        _calls.abandonAll();
        setReady( false ); // 저장소를 놓은 뒤 온 요청이 빈 저장소로 가지 않게 한다
        _store.linkStore( nullptr );
    }

    void UserContentService::onServiceTick( OnlineServiceHost& /*host*/, UnixMilliseconds /*now*/ )
    {
        _calls.publishPendingCount();
    }

    UserContentServiceResult UserContentService::validateUpload( const UserContentUploadRequest& request ) const
    {
        if ( request._bytes.empty() )
            return UserContentServiceResult::fail( OnlineError::kInvalidRequest );
        if ( VectorUtil::contains( _config._listKind, request._kind ) == false )
            return UserContentResult::UnknownKind;
        if ( request._bytes.size() > static_cast<size_t>( _config._maxContentBytes ) )
            return UserContentResult::TooLarge;
        return UserContentResult::Ok;
    }

    template <typename TMethod>
    void UserContentService::submitCall( OnlineServerCall<TMethod> call, const UserContentCallInput& input, typename TMethod::Request request )
    {
        using Reply = typename TMethod::Reply;
        using Done  = ServiceStoreCallResult<UserContentServiceResult, Reply>;
        _store.submit( [request = std::move( request ), input]( IServiceStoreConnection& connection )
        {
            Done done;
            done._serviceResult = UserContentStoreJobs::run( TMethod{}, connection, request, input, done._reply );
            if constexpr ( OnlineReplyHasResult<Reply>::value )
                done._reply._result = done._serviceResult._result; // 업무 결과는 응답의 결과 칸으로 간다
            return done;
        }, [this, call]( const Done& done )
        { (void)finish( call, done._serviceResult, done._reply ); } ); // 모르는 표지는 호출 표가 경고한다
    }

    void UserContentService::submitUploadReplay( OnlineServerCall<UserContentMethod::Upload> call, const UserContentCallInput& input, Duration retryAfter )
    {
        using Done = ServiceStoreCallResult<UserContentServiceResult, UserContentUploadReply>;
        _store.submit( [input]( IServiceStoreConnection& connection )
        {
            Done done;
            done._serviceResult = UserContentStoreLogic::findUploaded( connection, input, done._reply );
            return done;
        }, [this, call, retryAfter]( const Done& done )
        {
            if ( done._serviceResult.hasError( OnlineError::kNotFound ) )
                failRateLimited( call._callID, retryAfter );
            else
                (void)finish( call, done._serviceResult, done._reply );
        } );
    }

    void UserContentService::failRateLimited( uint64 callID, Duration retryAfter )
    {
        BitWriter detail;
        OnlineError::writeRetryAfter( detail, retryAfter );
        (void)_calls.fail( callID, OnlineError::kRateLimited, &detail );
    }

    template <typename TMethod>
    void UserContentService::handleCall( OnlineServerCall<TMethod> call, const OnlineCallContext& context, const typename TMethod::Request& request )
    {
        constexpr bool kIsUpload  = std::is_same_v<TMethod, UserContentMethod::Upload>;
        constexpr bool kIsCounted = kIsUpload || std::is_same_v<TMethod, UserContentMethod::Report>;

        if ( _store.hasStore() == false )
        {
            (void)fail( call, OnlineError::kUnavailable ); // 내려가는 중이다
            return;
        }
        // 계정 · 시각 · 키 · 난수 · 표시 이름 · 상한은 서버가 정한다. 요청 본문에는 종류 · 바이트 · 키 · 사유만 있다
        UserContentCallInput input;
        input._accountID            = context._accountID;
        input._now                  = context._now;
        input._keyHigh              = context._idempotencyKey.getHigh();
        input._keyLow               = context._idempotencyKey.getLow();
        input._maxContentPerAccount = _config._maxContentPerAccount;
        input._listHiddenAuthor     = _config._listHiddenAuthorSanction;
        if constexpr ( kIsUpload )
        {
            // 종류 · 크기는 저장소와 올리기 창을 쓰기 전에 가른다
            const UserContentServiceResult checked = validateUpload( request );
            if ( checked != UserContentResult::Ok )
            {
                UserContentUploadReply reply;
                reply._result = checked._result;
                (void)finish( call, checked, reply );
                return;
            }
            AccountIdentity identity;
            if ( _pDirectory != nullptr && _pDirectory->tryGetIdentity( context._accountID, identity ) )
                input._authorName = identity._displayName;
        }
        if constexpr ( kIsCounted )
        {
            input._uniqueID                   = SecureRandom::nextUint64();
            const SharedWindowLimit limit     = kIsUpload ? _config.getUploadLimit() : _config.getReportLimit();
            const string            windowKey = kIsUpload ? UserContentUploadWindowKey{ context._accountID }.str() : UserContentReportWindowKey{ context._accountID }.str();
            _uniqueSetWindowCall.insert( call._callID );
            // 요청은 사본으로 쥔다(답이 올 때 본문은 이미 없다). 참조를 그대로 잡으면 const 사본이 되어 저장 일로 옮기지 못한다
            _rateWindow.record( windowKey, limit, [this, call, input, request = typename TMethod::Request( request )]( const SharedWindowDecision& decision ) mutable
            {
                _uniqueSetWindowCall.erase( call._callID );
                if ( decision.isAllowed() )
                {
                    submitCall<TMethod>( call, input, std::move( request ) );
                    return;
                }
                if ( decision._result != SharedWindowResult::OverLimit )
                {
                    (void)failCall( call._callID, decision.getError() ); // 캐시가 세지 못했다
                    return;
                }
                if constexpr ( kIsUpload )
                    submitUploadReplay( call, input, decision._retryAfter );
                else
                    failRateLimited( call._callID, decision._retryAfter );
            } );
        }
        else
        {
            submitCall<TMethod>( call, input, request );
        }
    }

    // 프로토콜 표의 메서드마다 한 벌 — 몸통이 이 TU 에 있어 표가 부르는 꼴을 여기서 만든다
    template void UserContentService::handleCall<UserContentMethod::Upload>( OnlineServerCall<UserContentMethod::Upload>, const OnlineCallContext&, const UserContentUploadRequest& );
    template void UserContentService::handleCall<UserContentMethod::List>( OnlineServerCall<UserContentMethod::List>, const OnlineCallContext&, const UserContentListRequest& );
    template void UserContentService::handleCall<UserContentMethod::Download>( OnlineServerCall<UserContentMethod::Download>, const OnlineCallContext&, const UserContentKeyRequest& );
    template void UserContentService::handleCall<UserContentMethod::Report>( OnlineServerCall<UserContentMethod::Report>, const OnlineCallContext&, const UserContentReportRequest& );
    template void UserContentService::handleCall<UserContentMethod::Delete>( OnlineServerCall<UserContentMethod::Delete>, const OnlineCallContext&, const UserContentKeyRequest& );
} // namespace sw
