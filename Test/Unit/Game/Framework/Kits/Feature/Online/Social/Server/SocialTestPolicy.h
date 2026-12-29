/**
 * @file SocialTestPolicy.h
 * @brief 친구 키트 테스트가 쓰는 운영 값입니다(Tests 폴더 — 배포에 없다). 서버 설정 `Config/Server/Online/Hub.online.json` 의 값과 같게 둔다.
 */
#pragma once
#include "Game/Framework/Kits/Feature/Online/Social/Server/GuildLogic.h"
#include "Game/Framework/Kits/Feature/Online/Social/Server/SocialCounts.h"

namespace sw::test
{
    struct SocialTestPolicy
    {
        static constexpr Duration kWeek = Duration::fromMilliseconds( 604800000 ); ///< 7 일

        static SocialLinkSettings makeLinks()
        {
            SocialLinkSettings policy;
            policy._maxFriend   = 200;
            policy._maxIncoming = 100;
            policy._maxOutgoing = 100;
            policy._maxBlocked  = 500;
            return policy;
        }

        static GuildSettings makeGuild()
        {
            GuildSettings policy;
            policy._maxMember           = 100;
            policy._maxApplication      = 50;
            policy._maxStorageGrant     = 32;
            policy._minRecruitRole      = GuildRole::Officer;
            policy._minAnnouncementRole = GuildRole::Officer;
            policy._minStorageRole      = GuildRole::Officer;
            policy._inviteLifetime      = kWeek;
            policy._applicationLifetime = kWeek;
            policy._activity            = makeActivity();
            return policy;
        }

        static GuildActivitySettings makeActivity()
        {
            constexpr Duration  kDay = Duration::fromDays( 1 );
            GuildActivitySettings policy;
            policy._currency               = "cur.gold";
            policy._dailyDonationLimit     = 1000;
            policy._experiencePerCurrency  = 1;
            policy._checkInExperience      = 50;
            policy._checkInFunds           = 20;
            policy._questPeriod            = kWeek;
            policy._warDuration            = Duration::fromSeconds( 10 );
            policy._baseProtection         = Duration::fromHours( 1 );
            policy._maxActiveBuff          = 2;
            policy._minBuffRole            = GuildRole::Officer;
            policy._minWarRole             = GuildRole::Officer;
            policy._listQuest              = { { "donate_weekly", GuildQuestMetric::Donation, 50, 50, 30 }, { "checkin_weekly", GuildQuestMetric::CheckIn, 3, 200, 100 } };
            policy._listBuff               = { { { "xp_boost", GuildEffect::ExperienceBonus, 10, 50, 1 }, kDay },
                                               { { "funds_boost", GuildEffect::FundsBonus, 10, 100, 2 }, kDay },
                                               { { "war_banner", GuildEffect::WarScoreBonus, 20, 150, 2 }, kDay } };
            policy._listBase               = { { { "harbor", GuildEffect::FundsBonus, 10, 50, 1 } }, { { "quarry", GuildEffect::ExperienceBonus, 10, 200, 2 } },
                                               { { "castle", GuildEffect::WarScoreBonus, 20, 50, 1 }, GuildBaseTier::Castle } };
            return policy;
        }
    };
} // namespace sw::test
