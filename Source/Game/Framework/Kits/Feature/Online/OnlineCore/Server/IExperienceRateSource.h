/**
 * @file IExperienceRateSource.h
 * @brief 계정에 지금 걸린 경험치 배율을 묻는 인터페이스입니다. 서버 디렉터리 키트가 채널 배율로 구현하고, 경험치를 주는 키트가 읽습니다.
 * @details 서비스 스레드에서만 부른다. 저장소 일에 넘길 때는 값을 읽어 함께 넘긴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServerKitName.h"

namespace sw
{
    /**
     * @class IExperienceRateSource
     * @brief 경험치 배율 조회 인터페이스입니다.
     */
    class IExperienceRateSource
    {
    public:
        static constexpr const utf8* kProviderKit = OnlineServerKitName::kServerDirectory; ///< 이 인터페이스를 내는 키트다(`OnlineServerKit`)
        static constexpr int32       kBasePercent = 100;                                   ///< 배율이 없을 때의 값(%)

        IExperienceRateSource()          = default;
        virtual ~IExperienceRateSource() = default;

        IExperienceRateSource( const IExperienceRateSource& )            = delete;
        IExperienceRateSource& operator=( const IExperienceRateSource& ) = delete;

        /** @brief @p accountID 가 지금 받는 경험치 배율(%)입니다. */
        virtual int32 getExperiencePercent( AccountID accountID ) const = 0;
    };
} // namespace sw
