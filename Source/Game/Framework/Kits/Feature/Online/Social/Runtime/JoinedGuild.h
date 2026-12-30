/**
 * @file JoinedGuild.h
 * @brief 길드 화면이 읽는 내 길드 한 벌입니다. 소셜 클라이언트로 길드 요청을 내고 마지막 답을 듭니다. 길드가 없으면 공개 길드와 받은 초대를 듭니다.
 * @details 값은 모두 서버가 답한 것입니다. 활동 요청(출석 · 납품 · 버프 · 거점)은 답에 담긴 활동을 그대로 쓰고, 창고 요청은 창고만, 그 밖의 행동은 `refresh` 로 모두 다시 읽습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialClient.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

namespace sw
{
    /**
     * @class JoinedGuild
     * @brief 내 길드 한 벌입니다. 게임 스레드에서 씁니다.
     */
    class SW_KIT_API JoinedGuild final
    {
    public:
        JoinedGuild();
        JoinedGuild( const JoinedGuild& )            = delete; // 응답 델리게이트가 this 를 가리킨다
        JoinedGuild& operator=( const JoinedGuild& ) = delete;

        /** @brief 로그인한 계정입니다(게임이 계정 키트에서 읽어 넣는다). 바뀌면(로그아웃 포함) 앞 계정의 길드를 버립니다. */
        void setAccountID( AccountID accountID );
        /** @brief 내 길드를 다시 읽습니다. 길드가 없으면 공개 길드와 초대만 남습니다. */
        void refresh( OnlineSessionSubsystem& session );
        /** @brief 길드를 바꾸는 요청 하나를 보냅니다. 답이 오면 성공 · 거절을 세고 그 요청이 바꾼 것을 맞춥니다. */
        template <typename TKey>
        void send( OnlineSessionSubsystem& session, const typename SocialClient::MethodOf<TKey>::Request& request )
        {
            using Reply   = typename SocialClient::MethodOf<TKey>::Reply;
            using Handler = void ( JoinedGuild::* )( const OnlineResult<Reply>& ); // 받을 수 없는 답 형식이면 맞는 `onAction` 이 없어 컴파일이 멈춘다
            (void)session.get<SocialClient>().call<TKey>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<Reply>, static_cast<Handler>( &JoinedGuild::onAction ), this ) );
        }

        const GuildBrowseInfo&          getBrowse() const { return _browse; }
        const GuildInfo&                getGuild() const { return _guild; }
        const GuildActivityInfo&        getActivity() const { return _activity; }
        const vector<GuildApplication>& getApplications() const { return _listApplication; }
        const vector<GuildStorageItem>& getStorage() const { return _listStorage; }
        /** @brief 내가 준 창고 꺼내기 허용입니다. */
        const vector<GuildStorageGrant>& getGrants() const { return _listGrant; }
        AccountID                        getAccountID() const { return _accountID; }
        /** @brief 받은 길드 초대 수입니다. */
        int32 getInviteCount() const { return static_cast<int32>( _browse._listInvite.size() ); }
        /** @brief 공지의 UTF-8 바이트 수입니다. */
        int32 getAnnouncementSize() const { return static_cast<int32>( _guild._announcement.size() ); }
        /** @brief 내가 준 허용의 남은 한도 합입니다. */
        int64 getGrantRemaining() const;

        uint64 getGuildID() const { return _browse._myGuildID; }
        int32  getMemberCount() const { return _guild._memberCount; }
        /** @brief 내 길드의 임원(`Officer`) 수입니다. */
        int32 getOfficerCount() const;
        int32 getApplicationCount() const { return static_cast<int32>( _listApplication.size() ); }
        int64 getFunds() const { return _activity._funds; }
        /** @brief 길드 창고에 든 양의 합입니다. */
        int64 getStorageAmount() const;
        /** @brief 내 길드가 가진 거점 수입니다. */
        int32 countOwnedBases() const;
        /** @brief 켜져 있는 길드 버프 수입니다. */
        int32 countActiveBuffs() const;
        /** @brief 내 길드가 끼인 전쟁 수입니다. */
        int32 countWars() const;
        /** @brief 마감 시각이 지났지만 아직 다시 읽지 않은 내 전쟁 수입니다. 정산은 서버가 다음 읽기에서 합니다. */
        int32 countEndedWars() const;
        /** @brief 내 길드가 끼인 전쟁에서 내 쪽 점수의 합입니다. */
        int64 getWarScore() const;
        /** @brief 받은 초대를 뺀 공개 길드 수입니다. */
        int32 getOpenGuildCount() const { return static_cast<int32>( _browse._listOpen.size() ); }
        /** @brief 거점 전쟁의 마감 시각이 지났는지입니다(이 기계 시계, 보이기용). */
        static bool isWarOver( const GuildBaseView& base );
        /** @brief 서버가 적용한 행동 수입니다. */
        int32 getDoneCount() const { return _doneCount; }
        /** @brief 서버가 거절한 행동 수입니다. */
        int32 getRefusedCount() const { return _refusedCount; }
        /** @brief 답을 받을 때마다 커지는 수입니다. 화면이 다시 그릴지 판단합니다. */
        uint64 getRevision() const { return _revision; }

    private:
        /** @brief 내 길드가 주인이거나 공격 쪽인 거점 전쟁이면 true 입니다. */
        bool isMyWar( const GuildBaseView& base ) const;
        // `send` 의 답이다. 답이 바뀐 것을 담는 요청은 그 답만 쓰고, 그 밖과 거절은 모두 다시 읽는다.
        void onAction( const OnlineResult<GuildInfoReply>& result );
        void onAction( const OnlineResult<SocialResultReply>& result );
        void onAction( const OnlineResult<GuildStorageReply>& result );
        void onAction( const OnlineResult<GuildActivityReply>& result );
        /** @brief 행동의 답 하나를 셉니다. 거절이면 까닭을 남깁니다. */
        void recordAction( bool bOk, uint16 errorCode, SocialResult result );
        /** @brief 답을 받은 세션으로 모두 다시 읽습니다. 세션이 내려갔으면 읽지 않습니다. */
        void refreshAfterAction();
        /** @brief 길드 창고의 첫 쪽을 다시 읽습니다. */
        void requestStorage( SocialClient& social );
        void onBrowse( const OnlineResult<GuildBrowseReply>& result );
        void onGuild( const OnlineResult<GuildInfoReply>& result );
        void onActivity( const OnlineResult<GuildActivityReply>& result );
        void onApplications( const OnlineResult<GuildApplicationsReply>& result );
        void onStorage( const OnlineResult<GuildStorageReply>& result );

    private:
        GuildBrowseInfo           _browse;
        GuildInfo                 _guild;
        GuildActivityInfo         _activity;
        vector<GuildApplication>  _listApplication;
        vector<GuildStorageItem>  _listStorage;
        vector<GuildStorageGrant> _listGrant;
        AccountID                 _accountID;
        uint64                    _revision;
        int32                     _doneCount;
        int32                     _refusedCount;
    };
} // namespace sw
