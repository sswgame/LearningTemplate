/**
 * @file HubProfileStore.h
 * @brief 서버가 계정마다 진행(`HubProfile`)을 쓰고 읽는 자리입니다 — 저장소 계약(`ServiceStore`) 위에 계정 id 하나가 레코드 하나(`vale_profile` 표, 키 `a<16자 id>`)입니다.
 * @details - 저장소는 전용 서버의 온라인 조립 저장소다. 맡길 때마다 찾는다(`HubServiceStoreSource` — 조립은 리로드 · 종료마다 다시 서므로 들고 있지 않는다).
 *            서버 여럿이 같은 DB 를 쓰면 같은 레코드를 본다 — 쓰기는 읽었거나 마지막으로 쓴 판(`ServiceRecord::_version`)을 조건으로 걸어, 다른 서버가 그새 쓴 진행을 덮지 않는다.
 *          - 계정마다 쓰기는 하나씩만 맡긴다. 쓰는 중에 또 저장하면 가장 새 바이트만 들고 있다가 앞 쓰기가 끝나면 그 판으로 맡긴다(쓰기 합치기). 같은 계정의 읽기는
 *            남은 쓰기가 끝난 뒤에 맡긴다 — 끊긴 접속의 저장 뒤 재접속 읽기가 새 값을 읽는다.
 *          - 읽기가 없음(`NotFound`)이면 새 계정이고, 깨졌거나 저장소 오류면 그 접속을 받지 않는다 — 빈 진행으로 대신 들이면 다음 저장이 옛 진행을 덮는다.
 *          - 쓰기는 계정마다 저장소에 있다고 아는 바이트와 견주어 같으면 맡기지 않는다(언리얼 Push Model 처럼 바뀐 것만). 세션이 끝난 계정의 기억은 쓰기가 끝나면 지운다.
 *          - 바닥(`HubGroundRecord`)은 서버마다 레코드 하나(`hub_ground` 표, 키는 서버 id)다. 버리기 · 줍기는 바뀐 바닥과 그 사람들의 진행을 한 트랜잭션으로 쓴다(`requestExchange`) —
 *            쓰는 사이 서버가 죽어도 아이템이 둘이 되거나 사라지지 않는다. 교환은 하나씩만 맡기고, 맡기기를 기다리는 동안 들어온 것은 합친다. 지면 그 사람들의 쓰기를 멈추고
 *            (`takeGroundUpdate`) 서버가 저장소의 것으로 되돌린다.
 *          - 일의 완료(`complete`)는 저장소를 거두는 쪽(온라인 조립)이 부른다. 일은 이 객체가 아니라 함께 드는 받은 편지함(`Inbox`)에 결과를 둔다 — 링크가 먼저 내려가도 일이 매달리지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Samples/Hub/Server/HubGroundItems.h"
#include "Game/Samples/Hub/Simulation/HubSimulation.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Deadline;

    template <typename TRecord>
    class ServiceRecordTable;

    /** @brief 지금 서 있는 저장소와, 그 안에서 이 서버의 바닥을 가리키는 번호입니다. */
    struct HubServiceStorage
    {
        ServiceStore* _pStore{ nullptr }; ///< 조립이 서 있지 않으면 nullptr
        uint64        _serverID{ 0 };     ///< 서버 설정의 id(`ServerBus::getServerID`)
    };

    /** @brief 진행 저장소를 찾는 곳입니다. 지금 저장소가 없으면(조립이 서 있지 않다) 저장소 칸이 비어 있다. */
    using HubServiceStoreSource = Delegate<HubServiceStorage()>;

    /** @brief 끝난 읽기 하나입니다. */
    struct HubProfileLoad
    {
        HubProfile _profile{};
        uint64     _accountID{ 0 };
        uint8      _bOk{ SW_FALSE };    ///< 읽었거나 새 계정이다. 거짓이면 그 접속을 받지 않는다
        uint8      _bFound{ SW_FALSE }; ///< 저장된 진행이 있었다(거짓이면 새 계정 — `_profile` 은 기본값)
    };

    /** @brief 교환에 함께 쓰는 계정 하나의 진행입니다. */
    struct HubExchangeProfile
    {
        HubProfile _profile{};
        uint64     _accountID{ 0 };
    };

    /** @brief 바닥 레코드의 소식입니다(`HubProfileStore::takeGroundUpdate`). */
    struct HubGroundUpdate
    {
        optional<HubGroundRecord> _loadedRecord{};      ///< 읽기가 끝났다(레코드가 없던 서버면 빈 바닥)
        vector<uint64>            _listFailedAccount{}; ///< 진 교환의 계정. 저장소의 진행이 세션의 것보다 옛것이다
        uint8                     _bLost{ SW_FALSE };   ///< 교환이 졌다 — 씬의 바닥을 거두고 다시 읽는다
    };

    /**
     * @class HubProfileStore
     * @brief 저장소에 계정 진행 읽기 · 쓰기를 맡기고 끝난 것을 꺼냅니다. 게임 스레드(서버 루프)에서 씁니다. 파일 머리말 참고.
     */
    REFLECT( DevReflect )
    class HubProfileStore final
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 진행 레코드의 표 이름입니다. 저장된 계정 진행의 열쇠라 바꾸지 않는다 — 흡수한 게임 LanternVale 이 쓴 진행을 허브가 이어 읽는다. */
        static constexpr const utf8* kTableName = "vale_profile";
        /** @brief 바닥 레코드의 표 이름입니다. 저장된 바닥의 열쇠라 바꾸지 않는다. */
        static constexpr const utf8* kGroundTableName = "hub_ground";

        HubProfileStore();

        /** @brief 저장소를 찾는 곳을 겁니다. 빈 것을 걸면 새 일을 맡기지 않습니다(맡긴 일은 저장소가 끝낸다). */
        void linkStoreSource( HubServiceStoreSource source ) { _source = std::move( source ); }
        bool isBound() const { return _source.isBound(); }

        /** @brief 계정의 진행 읽기를 맡깁니다. 그 계정의 쓰기가 남았으면 끝난 뒤에 맡깁니다. 저장소가 없으면 받지 않는 읽기 결과가 다음 `poll` 에 나온다. */
        void requestLoad( uint64 accountID );
        /**
         * @brief 진행을 쓰도록 맡깁니다. 그 계정이 저장소에 있다고 아는 바이트(쓰는 중이면 기다리는 바이트)와 같으면 맡기지 않고 false 입니다.
         * @details 읽은 적이 없는 계정(판을 모른다)은 쓰지 않고 오류를 남긴다 — 조건 없이 쓰면 다른 서버의 진행을 덮는다.
         */
        bool requestSave( uint64 accountID, const HubProfile& profile );
        /** @brief 이 서버의 바닥 읽기를 맡깁니다. 결과는 `poll` 뒤의 `takeGroundUpdate` 에 나온다. 저장소가 없거나 바닥의 일이 남아 맡기지 못했으면 false 입니다. */
        [[nodiscard]] bool requestGroundLoad();
        /**
         * @brief 바뀐 바닥 @p record 와 그 사이 가방이 바뀐 계정들의 진행을 한 트랜잭션으로 쓰도록 맡깁니다.
         * @details 그 계정의 쓰기가 남았으면 끝난 뒤에 맡긴다. 맡길 때까지는 뒤에 들어온 교환 · 저장이 합쳐진다. 결과가 졌거나 계정 · 바닥의 판을 모르면
         *          `takeGroundUpdate` 가 `_bLost` 로 알린다.
         */
        void requestExchange( const HubGroundRecord& record, const vector<HubExchangeProfile>& listProfile );
        /** @brief 지난 호출 뒤 `poll` 이 거둔 바닥의 소식을 꺼냅니다. */
        HubGroundUpdate takeGroundUpdate();
        /** @brief 계정의 세션이 끝났습니다 — 그 계정의 쓰기가 모두 끝나면 기억(바이트 · 판)을 지웁니다(쓰는 중이 아니면 바로). */
        void releaseAccount( uint64 accountID );
        /** @brief 끝난 일을 거둬 끝난 읽기를 @p outListLoad 뒤에 붙입니다. 기다리던 쓰기 · 읽기를 이어 맡깁니다. 쓰기 결과는 일이 로그로 남겼다. */
        void poll( vector<HubProfileLoad>& outListLoad );

        /** @brief 저장소의 끝난 일이 생길 때까지(또는 @p deadline 까지) 기다립니다 — 그 뒤 `poll` 이 거둡니다. 저장소가 없으면 false 입니다. */
        [[nodiscard]] bool waitCompletions( const Deadline& deadline ) const;
        /** @brief 맡긴 뒤 아직 거두지 않은 일 수입니다. */
        int32 getPendingCount() const { return _pendingJobCount; }
        /** @brief 지금 저장소의 레코드 상한(서버 설정 `_limit._maxRecordBytes`)에 드는 가방의 바이트 상한입니다. 저장소가 없으면 형식의 끝(`HubProfile::kMaxBagBytes`)입니다. */
        int32 getMaxBagBytes() const;

        /** @brief 진행 표(`kTableName`)입니다. */
        static const ServiceRecordTable<HubProfile>& getTable();
        /** @brief 바닥 표(`kGroundTableName`)입니다. */
        static const ServiceRecordTable<HubGroundRecord>& getGroundTable();
        /** @brief 견주기용 바이트입니다 — 표가 싣는 바이트 그대로(같으면 쓰지 않는다). 칸이 선언 범위 밖이면 false 이고 @p outBytes 는 비웁니다. */
        [[nodiscard]] static bool encodeRecord( const HubProfile& profile, vector<uint8>& outBytes );

        /** @brief 일이 결과를 두는 곳입니다(일과 저장소가 함께 든다 — 파일 머리말). */
        struct Completion
        {
            HubProfile         _profile{}; ///< 읽은 진행 · 쓴 진행
            vector<uint8>      _bytes{};   ///< 그 진행의 견주기용 바이트
            uint64             _accountID{ 0 };
            uint64             _version{ 0 }; ///< 읽은 판 · 쓴 판
            ServiceStoreResult _result{ ServiceStoreResult::Unavailable };
            uint8              _bWrite{ SW_FALSE };
        };
        /** @brief 교환에 든 계정 하나의 쓰기입니다. */
        struct AccountWrite
        {
            HubProfile    _profile{};
            vector<uint8> _bytes{};
            uint64        _accountID{ 0 };
            uint64        _expectedVersion{ ServiceRecord::kAbsentVersion };
        };
        /** @brief 끝난 바닥 읽기나 교환 하나입니다. */
        struct GroundCompletion
        {
            HubGroundRecord      _record{};
            vector<AccountWrite> _listAccount{}; ///< 교환에 함께 쓴 진행
            uint64               _version{ ServiceRecord::kAbsentVersion };
            ServiceStoreResult   _result{ ServiceStoreResult::Unavailable };
            uint8                _bWrite{ SW_FALSE };
        };
        struct Inbox
        {
            mutex                                          _mutex;
            vector<Completion> _listCompletion             SW_GUARDED_BY( _mutex ){}; ///< `_mutex` 아래 — 완료는 저장소를 거두는 스레드가, 꺼내기는 링크가 한다
            vector<GroundCompletion> _listGroundCompletion SW_GUARDED_BY( _mutex ){};

            void push( Completion completion )
            {
                scoped_lock<mutex> lock{ _mutex };
                _listCompletion.push_back( std::move( completion ) );
            }
            void push( GroundCompletion completion )
            {
                scoped_lock<mutex> lock{ _mutex };
                _listGroundCompletion.push_back( std::move( completion ) );
            }
        };

    public:
        /** @brief 계정 하나의 기억입니다. */
        struct AccountState
        {
            vector<uint8>          _storedBytes{};                            ///< 저장소에 있다고 아는 바이트(읽었거나 쓴 것). 비면 레코드가 없다
            vector<uint8>          _writingBytes{};                           ///< 맡긴 쓰기의 바이트(`_bWriting`)
            vector<uint8>          _queuedBytes{};                            ///< 쓰는 중에 들어온 가장 새 바이트(`_bQueued`)
            HubProfile             _queuedProfile{};                          ///< 그 바이트의 진행
            uint64                 _version{ ServiceRecord::kAbsentVersion }; ///< 쓰기 조건으로 걸 판
            uint8                  _bKnown       : 1;                         ///< 판을 안다(읽었거나 쓴 뒤다)
            uint8                  _bWriting     : 1;                         ///< 맡긴 쓰기가 아직 거두어지지 않았다
            uint8                  _bQueued      : 1;                         ///< 쓰기가 끝나면 맡길 바이트가 있다
            uint8                  _bLoadWaiting : 1;                         ///< 쓰기가 끝나면 맡길 읽기가 있다
            uint8                  _bReleased    : 1;                         ///< 세션이 끝났다 — 쓰기가 끝나면 지운다
            [[maybe_unused]] uint8 _reserved     : 3;

            AccountState()
                : _bKnown{ SW_FALSE }
                , _bWriting{ SW_FALSE }
                , _bQueued{ SW_FALSE }
                , _bLoadWaiting{ SW_FALSE }
                , _bReleased{ SW_FALSE }
                , _reserved{ 0 }
            {
            }
        };

    private:
        /** @brief 바닥 레코드의 기억과 맡기기를 기다리는 교환입니다. */
        struct GroundState
        {
            HubGroundRecord                   _queuedRecord{};     ///< 기다리는 교환의 바닥(`_bQueued`)
            unordered_map<uint64, HubProfile> _mapQueuedProfile{}; ///< 기다리는 교환의 진행 — 그 계정의 저장도 여기에 합친다
            string                            _key{};
            uint64                            _version{ ServiceRecord::kAbsentVersion };
            uint8                             _bKnown{ SW_FALSE };
            uint8                             _bBusy{ SW_FALSE }; ///< 맡긴 읽기나 교환이 남았다
            uint8                             _bQueued{ SW_FALSE };
        };

        /** @brief 지금 저장소입니다. 묶이지 않았으면 nullptr 입니다. */
        ServiceStore* findBoundStore() const;
        /** @brief 계정 @p accountID 의 일을 맡길 저장소입니다. 없으면 오류를 남기고 실패 완료(@p bWrite 갈래)를 다음 `poll` 에 넣은 뒤 nullptr 입니다. */
        ServiceStore* findStoreOrPushFailure( const utf8* pPurpose, uint64 accountID, bool bWrite ) const;
        void          submitRead( uint64 accountID );
        void          submitWrite( uint64 accountID, AccountState& state, const HubProfile& profile, vector<uint8> bytes );
        /** @brief 기다리는 교환을 맡깁니다. 앞 교환이나 든 계정의 쓰기가 남았으면 그것이 끝날 때 다시 부른다. */
        void submitQueuedExchange();
        /** @brief 교환이 졌습니다 — @p listAccountID 와 기다리던 교환의 계정은 이 세션의 쓰기를 멈추고 바닥은 다시 읽을 때까지 모르는 것이 됩니다. */
        void failExchange( const vector<uint64>& listAccountID );
        /** @brief 끝난 바닥 읽기 · 교환 하나를 거둡니다. */
        void finishGround( GroundCompletion& completion );
        /** @brief `settleAccount` 를 부르고, 지울 계정이면 지웁니다. */
        void settleAccountByID( uint64 accountID );
        /** @brief 쓰기가 남지 않은 계정의 기다리던 읽기 · 지우기를 처리합니다. 계정을 지웠으면 true 입니다. */
        bool settleAccount( uint64 accountID, AccountState& state );

    private:
        HubServiceStoreSource _source;
        shared_ptr<Inbox>     _pInbox;
        PROPERTY( NoSave )
        unordered_map<uint64, AccountState> _mapAccount;
        vector<Completion>                  _listCompletionScratch;
        vector<GroundCompletion>            _listGroundScratch;
        GroundState                         _ground;
        HubGroundUpdate                     _groundUpdate; ///< `takeGroundUpdate` 가 꺼내 갈 소식
        PROPERTY( NoSave )
        uint64 _savedCount;
        PROPERTY( NoSave )
        uint64 _skippedSaveCount;
        int32  _pendingJobCount;
    };
} // namespace sw
