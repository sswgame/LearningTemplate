/**
 * @file IGameStateHost.h
 * @brief 게임 인스턴스 서브시스템(세이브 슬롯 · 미니게임 흐름 · 리플레이)이 인스턴스에서 쓰는 상태 스냅샷 · 세이브 막기 창구입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    enum class TeleportType : uint8; // Engine/World/Object/Component/SceneComponent.h

    struct CameraPresetDef;
    struct SaveBody;
    class FrameTimeBudget;
    class GameObject;
    class SaveBlockList;

    /** @brief 여러 프레임에 나눠 하는 복원(`IGameStateHost::advanceRestore`)이 어디까지 왔는지입니다. */
    ENUM()
    enum class StateRestoreProgress : uint8
    {
        None,       ///< 이어 할 복원이 없다(시작하지 않았거나 이미 끝을 돌려줬다)
        InProgress, ///< 예산이 닳았다. 다음 프레임에 다시 부른다
        Restored,   ///< 다 했다
        Failed,     ///< 졌다. 까닭은 알렸다
    };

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
        /**
         * @brief 덮을 씬을 돌아올 자리로 찍습니다. 같은 실행에서 되살릴 스냅숏 봉투를 @p outSnapshot 에, @p pOutSaveBody 가 있으면 세이브 목적의 본문도 함께 담습니다.
         * @details 컴포넌트 상태는 목적을 가리지 않아 한 번만 뜬다. 본문은 부르는 쪽이 칸 스택을 달리 감싼다(`GameStateSnapshot::wrapSaveEnvelope`). 하나라도 찍지 못하면 false 입니다. 세이브가 막힌 동안 본문을 청하면 거절한다.
         */
        [[nodiscard]] virtual bool captureSuspendedScene( vector<uint8>& outSnapshot, SaveBody* pOutSaveBody ) = 0;
        /** @brief 같은 목적으로 찍은 @p inBytes 로 씬과 게임 상태를 복원합니다. @p pOutMapObjectID 가 있으면 성공 때 찍을 때 id → 지금 id 표를 담는다. */
        [[nodiscard]] virtual bool restoreSnapshot( SerializePurpose purpose, const vector<uint8>& inBytes, unordered_map<uint64, uint64>* pOutMapObjectID ) = 0;
        /**
         * @brief `restoreSnapshot` 과 같은 복원을 여러 프레임에 나눠 시작합니다. @p inBytes 는 이 호출 뒤에 없어도 됩니다. 하던 복원이 있으면 버립니다.
         * @details 씬이 활성이 된 자리(`GameSceneSubsystem::SceneActivatedFunction`)에서만 쓴다 — 끝날 때까지 활성 씬을 틱하지 않는다. 시작한 뒤 활성 씬이 바뀌면 남은 복원은 버려진다.
         */
        virtual void beginRestore( SerializePurpose purpose, const vector<uint8>& inBytes ) = 0;
        /** @brief 시작한 복원을 시작한 @p budget 이 닳을 때까지 잇습니다. 끝(`Restored` · `Failed`)은 한 번만 돌려줍니다. */
        [[nodiscard]] virtual StateRestoreProgress advanceRestore( const FrameTimeBudget& budget ) = 0;
        /** @brief 활성 씬이 서버의 월드이면 true 입니다. */
        [[nodiscard]] virtual bool isInServerWorld() const = 0;
        /** @brief 세이브 막기 문입니다. */
        virtual SaveBlockList& getSaveBlockList() = 0;

        // ---- 월드 이동(`WorldSubsystem`)이 쓴다 — 시계 · 조종자 · 폰은 위 층의 형식이다 ----

        /** @brief 활성 씬의 게임 날짜입니다. 시계를 연 판 상태가 없으면 nullopt 입니다. */
        [[nodiscard]] virtual optional<int32> findGameDay() const = 0;
        /** @brief 떠나는 활성 씬에서 도착할 씬으로 데려갈 상태를 뜹니다(`CarriedState::capture`). 앞의 것은 버린다. 쓰지 못하면 오류를 남기고 false 입니다. */
        [[nodiscard]] virtual bool captureCarried( bool bProgress, bool bPlayer ) = 0;
        /** @brief 뜬 상태를 활성 씬에 얹고 버립니다(`CarriedState::apply`). @p teleport 가 `TeleportPhysics` 면 속도도 데려옵니다. 얹지 못한 것이 있으면 오류를 남기고 false 입니다. */
        [[nodiscard]] virtual bool applyCarried( TeleportType teleport ) = 0;
        /**
         * @brief 활성 씬의 플레이어 폰을 @p entrance 에 세웁니다(`CarriedState::placePlayersAt`). 자리가 없는 오브젝트거나 @p pTraveler 가 플레이어가 아니면 오류를 남기고 false 입니다.
         * @param pTraveler 이동한 플레이어의 폰이나 조종자 오브젝트입니다. nullptr 이면 모두 세웁니다.
         * @param teleport `TeleportPhysics` 면 달리던 속도를 입구가 바라보는 쪽으로 돌려 지킵니다.
         */
        [[nodiscard]] virtual bool placePlayersAt( const GameObject& entrance, const GameObject* pTraveler, TeleportType teleport ) = 0;
        /** @brief 이동하는 오브젝트 @p traveler 가 다른 기계의 플레이어가 조종하는 폰(이나 그 조종자)이면 true 입니다 — 화면 효과 · 카메라를 이 기계의 화면에 걸지 않는다. */
        [[nodiscard]] virtual bool isRemotePlayer( const GameObject& traveler ) const = 0;
        /** @brief @p pTraveler(nullptr 이면 모두)를 따라가는 화면 카메라를 프리셋 @p preset 에 붙듭니다. 빈 키면 놓습니다. 저장하지 않으므로 떠난 씬으로 돌아와도 남지 않는다. */
        virtual void holdView( const GameObject* pTraveler, const CatalogKey<CameraPresetDef>& preset ) = 0;
        /** @brief @p pTraveler(nullptr 이면 모두)를 따라가는 화면 카메라의 선택 프리셋을 @p preset 으로 바꿉니다(`camera.preset` 과 같다). */
        virtual void selectView( const GameObject* pTraveler, const CatalogKey<CameraPresetDef>& preset ) = 0;
    };
} // namespace sw
