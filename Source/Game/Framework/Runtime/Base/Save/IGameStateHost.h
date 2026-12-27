/**
 * @file IGameStateHost.h
 * @brief 게임 인스턴스 서브시스템(세이브 슬롯 · 미니게임 흐름 · 리플레이)이 인스턴스에서 쓰는 상태 스냅샷 · 세이브 막기 창구입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"

namespace sw
{
    struct SaveBody;
    class SaveBlockList;

    /**
     * @class IGameStateHost
     * @brief 게임 상태 스냅샷을 찍고 되돌리는 쪽입니다. `GameInstance` 가 구현하고, 인스턴스가 서브시스템을 만들 때 넘긴다. 게임 스레드에서만 부릅니다.
     * @details 인스턴스 조립(`GameInstance`)은 게임플레이 카탈로그까지 만드는 맨 위 층이라, 아래 층이 그 형식을 부르면 링크에서 위 층에 닿는다.
     *          언리얼은 `UGameInstance` 와 그 서브시스템이 한 모듈(Engine)에 있어 이 경계가 없다. 여기는 층을 나눴으므로 아래 층은 이 인터페이스만 본다.
     */
    class IGameStateHost
    {
    public:
        virtual ~IGameStateHost() = default;

        /** @brief 지금 씬과 게임 상태를 @p purpose 목적으로 찍습니다(`GameInstance::captureSnapshot`). */
        virtual bool captureSnapshot( SerializePurpose purpose, vector<uint8>& outBytes ) = 0;
        /** @brief 지금 씬과 게임 상태를 세이브 목적으로 한 번 찍어 봉투 본문만 돌려줍니다(`GameStateSnapshot::wrapSaveEnvelope` 로 칸 스택을 달리 감싼다). 세이브가 막혔거나 찍지 못하면 false 입니다. */
        [[nodiscard]] virtual bool captureSaveBody( SaveBody& outBody ) = 0;
        /** @brief 같은 목적으로 찍은 @p inBytes 로 씬과 게임 상태를 복원합니다. @p pOutObjectIDMap 가 있으면 성공 때 찍을 때 id → 지금 id 표를 담는다. */
        [[nodiscard]] virtual bool restoreSnapshot( SerializePurpose purpose, const vector<uint8>& inBytes, unordered_map<uint64, uint64>* pOutObjectIDMap ) = 0;
        /** @brief 활성 씬이 서버의 월드이면 true 입니다. */
        [[nodiscard]] virtual bool isInServerWorld() const = 0;
        /** @brief 세이브 막기 문입니다. */
        virtual SaveBlockList& getSaveBlockList() = 0;
    };
} // namespace sw
