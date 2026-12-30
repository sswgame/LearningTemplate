/**
 * @file UserContentKitConfig.h
 * @brief 사용자 제작 콘텐츠 공유 키트의 서버 설정입니다(`_mapKit` 의 키트 설정 객체). 코드 기본값이 없다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Kits/Feature/Online/UserContent/Runtime/UserContentProtocol.h"
#include "Game/Framework/Runtime/Online/RateLimit/Server/SharedWindowCounter.h"
#include "Game/Framework/Runtime/Online/Sanction/ServiceSanctionState.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 사용자 제작 콘텐츠 공유 키트의 서버 설정입니다. 크기 · 수 · 속도 상한은 모두 여기서 읽는다. */
    REFLECT()
    struct SW_KIT_SERVER_API UserContentKitConfig
    {
        REFLECT_BODY();
        /** @brief 받는 콘텐츠 종류입니다(`[0-9a-z_-]`, 저장소 키의 첫 칸). 목록에 없는 종류의 올리기는 `UnknownType` 입니다. */
        PROPERTY( Required )
        vector<string> _listType{};
        /** @brief 콘텐츠 하나의 바이트 상한입니다. 넘는 올리기는 `TooLarge` 입니다. */
        PROPERTY( Required, Min = 1, Max = UserContentProtocol::kMaxContentBytes )
        int32 _maxContentBytes{ 0 };
        /** @brief 계정 하나가 올려 둘 수 있는 콘텐츠 수입니다(종류를 합쳐 센다). 채우면 `QuotaReached` 이고 지운 뒤 다시 올린다. */
        PROPERTY( Required, Min = 1, Max = 1000 )
        int32 _maxContentPerAccount{ 0 };
        /** @brief 계정 하나가 창(`_uploadSpan`) 하나에 올릴 수 있는 수입니다. 넘으면 `kRateLimited` 입니다. */
        PROPERTY( Required, Min = 1, Max = 1000 )
        int32 _uploadLimit{ 0 };
        /** @brief 계정 하나가 창(`_reportSpan`) 하나에 낼 수 있는 신고 수입니다. GM 신고 큐를 도배로 채우지 못하게 한다. */
        PROPERTY( Required, Min = 1, Max = 1000 )
        int32 _reportLimit{ 0 };
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _uploadSpan{};
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _reportSpan{};
        /** @brief 신고한 표식의 TTL 입니다. 이 기간 안의 재신고(같은 계정 · 같은 콘텐츠)는 새 신고가 되지 않습니다. 닫힌 신고의 보존(`_closedReportTTL`)과 맞춥니다. */
        PROPERTY( Required )
        ServiceTTLConfig _reportedTTL{};
        /** @brief 올린 계정에 이 제재가 걸려 있는 동안 그 콘텐츠를 다른 계정에게 숨깁니다. 빈 목록이면 숨기지 않습니다. */
        PROPERTY( Required )
        vector<ServiceSanctionType> _listHiddenAuthorSanction{};

        /** @brief 올리기의 서버 전체 창입니다. */
        SharedWindowLimit getUploadLimit() const { return SharedWindowLimit::fromWindow( _uploadLimit, _uploadSpan ); }
        /** @brief 신고의 서버 전체 창입니다. */
        SharedWindowLimit getReportLimit() const { return SharedWindowLimit::fromWindow( _reportLimit, _reportSpan ); }
    };
} // namespace sw
