#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Runtime/AdminProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Admin/Server/AdminService.h"
#include "Game/Framework/Kits/Feature/Online/Admin/Server/AdminStoreLogic.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IBalanceChangedListener.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ILiveEventControl.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IServerDirectoryControl.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IStaffDirectory.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IUserContentModeration.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotency.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDeletionHook.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDirectory.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountNameIndex.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountSessionControl.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

#include "Foundation/Reflection/ReflectionMacros.h"

// GM 키트의 서버 조립 — GM 서비스를 만든다. 표시 이름 · 접속 여부와 세션 끊기는 계정 키트, 지급 상한은 경제 키트의 원장 정책(필수 의존), 제재 알림은 버스를 쓴다.
// GM 포트는 플레이어 포트와 따로 사설망에 둔다 — GM 서비스는 서버 설정 `_adminServicePort` · `_adminListenAddress` 의 리슨으로 들어온 연결만 받는다(`AdminService::getExposure`).
// 0 이면 GM 리슨이 없어 이 키트를 켠 서버가 기동을 멈춘다(`OnlineServiceHost` 의 노출 검사). 설정은 `AdminKitConfig` 이다.

namespace sw
{
    /** @brief 레코드가 없을 때만 넣는 첫 관리자 하나입니다. */
    REFLECT()
    struct AdminSeedEntry
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 1 )
        int64 _accountID{ 0 };
        PROPERTY( Required )
        AdminRole _role{ AdminRole::None };
    };

    /** @brief GM 키트의 서버 설정입니다. */
    REFLECT()
    struct AdminKitConfig
    {
        REFLECT_BODY();
        PROPERTY()
        vector<AdminSeedEntry> _listSeedAdmin{};
        /** @brief Support 가 걸 수 있는 채팅 금지의 최대 일수입니다(감사 O-16). */
        PROPERTY( Required, Min = 1, Max = 3650 )
        int32 _supportMaxSanctionDays{ 0 };
        /** @brief Operator 가 걸 수 있는 채팅 금지 · 정지의 최대 일수입니다. 영구 정지와 그보다 긴 제재는 Super 의 일이다. */
        PROPERTY( Required, Min = 1, Max = 3650 )
        int32 _operatorMaxSanctionDays{ 0 };
        /** @brief Operator 가 걸 수 있는 매칭 제한의 최대 시간입니다. 그보다 긴 제한은 Super 의 일이다. */
        PROPERTY( Required, Min = 1, Max = 87600 )
        int32 _operatorMaxMatchBanHours{ 0 };
        /** @brief 제재 종류별로 걸거나 풀 수 있는 가장 낮은 등급입니다(Support 이상). */
        PROPERTY( Required )
        AdminRole _chatMuteRole{ AdminRole::None };
        PROPERTY( Required )
        AdminRole _suspendRole{ AdminRole::None };
        PROPERTY( Required )
        AdminRole _banRole{ AdminRole::None };
        PROPERTY( Required )
        AdminRole _matchBanRole{ AdminRole::None };
        /** @brief 채널 · 서버 범위 제재(입장 금지 · 채팅 금지)를 걸거나 풀 수 있는 가장 낮은 등급입니다(Support 이상). */
        PROPERTY( Required )
        AdminRole _scopedEntryBanRole{ AdminRole::None };
        PROPERTY( Required )
        AdminRole _scopedChatMuteRole{ AdminRole::None };
        /** @brief Operator 가 명령 하나로 자산 하나에 만들어 낼 수 있는 최대 양입니다(지급, GM 우편은 같은 자산의 첨부 합). 넘는 명령은 거절 감사 줄을 남긴다. */
        PROPERTY( Required, Min = 1, Max = 1000000000 )
        int64 _operatorMaxGrantAmount{ 0 };
        /** @brief Super 의 같은 상한입니다. Super 도 상한을 둬 오타 · 털린 계정 하나의 피해를 묶는다. */
        PROPERTY( Required, Min = 1, Max = 1000000000 )
        int64 _superMaxGrantAmount{ 0 };
        /** @brief Operator 가 명령 하나로 계정 하나에 발행할 수 있는 장비 개체 수입니다(지급 수량, GM 우편은 장비 첨부의 합). 원장 한 이동의 다리 수(16)를 넘지 못한다. */
        PROPERTY( Required, Min = 1, Max = 16 )
        int64 _operatorMaxEquipmentGrant{ 0 };
        /** @brief Super 의 같은 상한입니다. */
        PROPERTY( Required, Min = 1, Max = 16 )
        int64 _superMaxEquipmentGrant{ 0 };
        /** @brief 운영 롤백(원장 분개 거꾸로 적기)의 가장 낮은 등급입니다. Operator 아래면 기동이 실패합니다. */
        PROPERTY( Required )
        AdminRole _rollbackRole{ AdminRole::None };
        /** @brief 롤백 한 번이 고를 수 있는 가장 긴 기간(일)입니다. */
        PROPERTY( Required, Min = 1, Max = 3650 )
        int32 _rollbackMaxDays{ 0 };
        /** @brief 신고된 사용자 제작 콘텐츠를 내릴 수 있는 가장 낮은 등급입니다. Support 아래면 기동이 실패합니다. */
        PROPERTY( Required )
        AdminRole _contentTakeDownRole{ AdminRole::None };
    };

    namespace
    {
        /** @brief 채널 운영자 조치가 GM 을 대상으로 하지 못하게 등급을 읽어 줍니다. */
        class AdminStaffDirectory final : public IStaffDirectory
        {
        public:
            ServiceStoreResult readIsStaff( IServiceStoreConnection& connection, AccountID accountID, bool& outbStaff ) const override
            {
                AdminRole                role    = AdminRole::None;
                uint64                   version = 0;
                const ServiceStoreResult read    = AdminStoreLogic::readRole( connection, accountID, role, version );
                outbStaff                        = role != AdminRole::None;
                return read;
            }
        };

        /**
         * @class AdminOnlineServerKit
         * @brief GM 키트의 서버 조립입니다.
         */
        // 원장 정책은 필수다. GM 지급이 계정 상한을 보는 기준이라 경제 키트 없이 서면 카탈로그 상한을 넘겨 지급한다.
        class AdminOnlineServerKit final
            : public OnlineServerKit<OnlineKitRequired<const ILedgerPolicy>,
                                     OnlineKitOptional<IAccountDirectory, IAccountSessionControl, IBalanceChangedListener, IServerDirectoryControl, const IAccountNameIndex, ILiveEventControl,
                                                       const IUserContentModeration>>
        {
        public:
            AdminOnlineServerKit()
                : _staffDirectory{}
                , _service{}
                , _listSeed{}
                , _roleLimit{}
            {
            }

            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
            {
                AdminKitConfig kitConfig;
                expected<void> result = entry.readSettings( kitConfig );
                if ( result.has_value() == false )
                    return result;
                for ( const AdminSeedEntry& seed : kitConfig._listSeedAdmin )
                {
                    if ( seed._role == AdminRole::None || seed._role == AdminRole::Count )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "_listSeedAdmin needs a role of Viewer, Support, Operator or Super" } );
                }
                _listSeed                                  = std::move( kitConfig._listSeedAdmin );
                _roleLimit._supportMaxSanction             = Duration::fromDays( kitConfig._supportMaxSanctionDays );
                _roleLimit._operatorMaxSanction            = Duration::fromDays( kitConfig._operatorMaxSanctionDays );
                _roleLimit._operatorMaxMatchBan            = Duration::fromHours( kitConfig._operatorMaxMatchBanHours );
                _roleLimit._scopedRole                     = EnumArray<ServiceScopedSanctionKind, AdminRole>::makeKeyed( {
                    {ServiceScopedSanctionKind::EntryBan, kitConfig._scopedEntryBanRole},
                    {ServiceScopedSanctionKind::ChatMute, kitConfig._scopedChatMuteRole},
                } );
                _roleLimit._sanctionRole                   = EnumArray<ServiceSanctionKind, AdminRole>::makeKeyed( {
                    {ServiceSanctionKind::ChatMute, kitConfig._chatMuteRole},
                    { ServiceSanctionKind::Suspend,  kitConfig._suspendRole},
                    {     ServiceSanctionKind::Ban,      kitConfig._banRole},
                    {ServiceSanctionKind::MatchBan, kitConfig._matchBanRole},
                } );
                _roleLimit._operatorMaxGrant               = kitConfig._operatorMaxGrantAmount;
                _roleLimit._superMaxGrant                  = kitConfig._superMaxGrantAmount;
                _roleLimit._operatorMaxEquipmentGrant      = kitConfig._operatorMaxEquipmentGrant;
                _roleLimit._superMaxEquipmentGrant         = kitConfig._superMaxEquipmentGrant;
                _roleLimit._rollbackRole                   = kitConfig._rollbackRole;
                _roleLimit._rollbackMaxSpan                = Duration::fromDays( kitConfig._rollbackMaxDays );
                _roleLimit._contentTakeDownRole            = kitConfig._contentTakeDownRole;
                expected<void> registerServerServiceResult = registerServerService( context, entry, &_service );
                if ( registerServerServiceResult.has_value() == false )
                    return registerServerServiceResult;
                return ServiceIdempotency::addTTLRule( context, entry ).and_then( [&]
                { return exposeInterface<const IStaffDirectory>( context, entry, _staffDirectory ); } );
            }

            expected<void> start( OnlineServerKitContext& context, const Dependencies& interfaces, const UnorderedDependencies& ) override
            {
                AdminServiceDesc settings;
                settings._pDirectory           = interfaces.find<IAccountDirectory>();
                settings._pSessionControl      = interfaces.find<IAccountSessionControl>();
                settings._pBus                 = context._pBus;
                settings._pBalanceNotification = interfaces.find<IBalanceChangedListener>(); // 경제 키트(지급 · 회수 뒤 잔액 변경 알림)
                settings._pDirectoryControl    = interfaces.find<IServerDirectoryControl>();
                settings._pNameIndex           = interfaces.find<const IAccountNameIndex>(); // 접속하지 않은 계정도 이름으로 찾는다
                settings._pLiveEventControl    = interfaces.find<ILiveEventControl>();
                settings._pContentModeration   = interfaces.find<const IUserContentModeration>(); // 신고된 콘텐츠 내리기
                settings._roleLimit            = _roleLimit;
                if ( _service.initialize( *context._pStore, interfaces.get<const ILedgerPolicy>(), settings, context._metricRegistry ) == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the admin service needs the per-role limits" } );
                for ( const AdminSeedEntry& seed : _listSeed )
                {
                    _service.seedRole( static_cast<AccountID>( seed._accountID ), seed._role, context._now );
                }
                return {};
            }

            /** @brief 탈퇴한 계정의 GM 등급과 그 계정이 낸 GM 명령의 멱등 기록을 지운다(`AdminStoreLogic::deleteAccount`). */
            const IAccountDeletionHook* getAccountDeletionHook() const override { return &_accountDeletionHook; }

            /** @brief 종료 드레인이 기다릴 진행 중인 일 — 끝나지 않은 GM 호출. */
            int32 getOpenJobCount() const override { return _service.getOpenJobCount(); }

            void stop() override
            {
                // 맡긴 GM 명령과 첫 관리자 넣기를 회수한다 — 저장소를 종료하기 전.
                if ( isStarted() )
                    _service.shutdown();
            }

        private:
            AdminStaffDirectory                                                                               _staffDirectory;
            AdminService                                                                                      _service;
            vector<AdminSeedEntry>                                                                            _listSeed;
            AdminRoleLimit                                                                                    _roleLimit; ///< 키트 설정의 등급별 상한
            AccountDeletionHookFunction<&AdminStoreLogic::deleteAccount, IAccountDeletionHook::kFirstVersion> _accountDeletionHook;
        };
    } // namespace

    SW_GAME_REGISTER_ONLINE_SERVER_KIT( AdminOnlineServerKit, OnlineServerKitName::kAdmin );
} // namespace sw

#include "AdminOnlineServerKit.cpp.gen.inl"
