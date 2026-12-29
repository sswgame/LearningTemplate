/**
 * @file SquadGuildEntryStore.h
 * @brief 길드 보스 입장 기록을 남기는 서버 구현입니다 — 저장소 계약(`ServiceStore`) 위에 계정 하나가 레코드 하나(`squad_guild_entry` 표, 키 `a<16자 id>`)입니다.
 * @details - 입장 하나는 읽고 · 날짜를 넘기고 · 쓰고 · 판 조건으로 커밋하는 일이다(충돌이면 다시 읽는다). 두 서버가 같은 계정을 동시에 들여도 상한을 넘지 않는다.
 *          - 커밋 결과를 모르면(`Unavailable`) 입장을 주지 않는다 — 드문 장애에 한 번을 잃는 쪽이 더 주는 쪽보다 낫다(돈 · 아이템이 아니라 멱등 기록을 두지 않는다).
 *          - 저장소는 전용 서버의 온라인 조립 저장소이고 맡길 때마다 찾는다(조립은 리로드 · 종료마다 다시 선다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"
#include "Game/Samples/Hub/FeatureDemo/ISquadGuildEntryStore.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ServiceStore;
    template <typename TRecord>
    class ServiceRecordTable;

    /** @brief 계정 하나의 길드 보스 입장 기록입니다. */
    REFLECT()
    struct SquadGuildEntryRecord
    {
        REFLECT_BODY();

        PROPERTY()
        PeriodicProgress _progress{};

        PROPERTY( NoSave )
        ServiceRecordUnknownFields _unknownProperties{}; ///< 새 빌드가 쓴 칸을 들고 다시 쓴다
    };

    /**
     * @class SquadGuildEntryStore
     * @brief `ISquadGuildEntryStore` 의 저장소 구현입니다(모듈 부분).
     */
    class SquadGuildEntryStore final : public ISquadGuildEntryStore
    {
    public:
        static constexpr const utf8* kModuleProviderName = "SquadGuildEntryStore";
        /** @brief 입장 기록의 표 이름입니다. 저장된 횟수의 열쇠라 바꾸지 않는다. */
        static constexpr const utf8* kTableName = "squad_guild_entry";

        void requestLoad( const shared_ptr<SquadGuildEntryInbox>& pInbox, uint64 accountID ) override;
        void requestSpend( const shared_ptr<SquadGuildEntryInbox>& pInbox, uint64 accountID, const PeriodicProgressRules& rules, const hashed_string& allowanceID, int64 day ) override;

        /** @brief @p store 에 읽기 일을 맡깁니다(`requestLoad` 의 본문). */
        static void submitLoad( ServiceStore& store, const shared_ptr<SquadGuildEntryInbox>& pInbox, uint64 accountID );
        /** @brief @p store 에 입장 일을 맡깁니다(`requestSpend` 의 본문). */
        static void submitSpend( ServiceStore& store, const shared_ptr<SquadGuildEntryInbox>& pInbox, uint64 accountID, const PeriodicProgressRules& rules, const hashed_string& allowanceID,
                                 int64 day );
        /** @brief 입장 표(`kTableName`)입니다. */
        static const ServiceRecordTable<SquadGuildEntryRecord>& getTable();
    };
} // namespace sw
