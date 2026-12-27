/**
 * @file StealthDemoComponent.h
 * @brief 수배 · 감금 · 감시 공용 시스템의 시연입니다. 관찰자가 발각하면 법이 보는 중이 되고, 범죄 · 항복 · 수감 · 탈옥을 개발 명령으로 겁니다.
 * @details 시나리오: `dev/game/automation/gameplay/stealth.scenario.xml`(무대 maps/gameplay/stealth_demo, 법 데이터 definitions/gameplay/stealth.law.xml).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Law/CustodyState.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /**
     * @class StealthDemoComponent
     * @brief 플레이어(`_playerName`) 한 명의 수배 · 구금 처지를 들고, 결과를 상태 칸에 적습니다.
     */
    REFLECT( Category = "FeatureDemo", DisplayName = "Stealth Demo", Tooltip = "Wanted level, arrest and jail driven by stealth observers" )
    class StealthDemoComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit StealthDemoComponent( GameObject& owner );
        ~StealthDemoComponent() override;

        /** @brief 플레이어 자리에서 범죄를 저지릅니다. 씬의 목격자가 보면 신고합니다. @p regionID 가 비면 이 시연의 지역이고, 다른 지역(진영)의 죄는 그 관할에만 쌓입니다. */
        [[nodiscard]] bool commitCrime( const hashed_string& crimeID, const hashed_string& regionID );
        /** @brief 항복합니다(체포). 현상금이 형기가 됩니다. 감옥에 닿기(`escort`)까지는 압송 중입니다. */
        [[nodiscard]] bool surrender();
        /** @brief 체포된 플레이어를 감옥 @p cellName 으로 압송합니다. 닿으면 가두고 소지품을 압수합니다. */
        [[nodiscard]] bool escort( const hashed_string& cellName );
        /** @brief NPC · 몬스터 @p objectName 을 형기 없이 @p cellName 에 가둡니다. */
        [[nodiscard]] bool confine( const hashed_string& objectName, const hashed_string& cellName );
        /** @brief 탈옥합니다. */
        [[nodiscard]] bool escape( const hashed_string& cellName );
        /** @brief 형기를 @p days 일 치릅니다. 다 치르면 풀려납니다. */
        void serveDays( int32 days, const hashed_string& cellName );
        /** @brief 보석금을 내고 나옵니다. */
        [[nodiscard]] bool payBail( const hashed_string& cellName );

    protected:
        void               serializeGameState( StateIO& io ) override;
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;

    private:
        /** @brief 플레이어 오브젝트의 id 입니다. 없으면 0 입니다. */
        uint64      findPlayerID() const;
        GameObject* findPlayer();
        /** @brief 압송 중이면 한 걸음 걷고, 닿았으면 가둡니다. */
        void advanceEscort( GameSeconds frameTime );
        /** @brief 수배를 쫓는 보안관이 플레이어를 보는지 법에 알립니다. */
        void updateLawSight();
        /** @brief 지금 수배 단계의 추적 세력을 씬의 초소와 출동 관리자(`DispatchComponent`, 있으면)에서 보내거나 거둡니다. */
        void dispatchPursuit();
        /** @brief 감옥 @p cellName 에서 플레이어를 내보냅니다. @p bReturnBelongings 면 압수품을 먼저 돌려줍니다. */
        void leaveCell( const hashed_string& cellName, bool bReturnBelongings );
        /** @brief 처지를 감시 칸에 적습니다. */
        void refreshRecord();

    private:
        PROPERTY( Category = "Data", DisplayName = "Law Data" )
        AssetRef<LawCatalog> _lawDataPath{};
        PROPERTY( Category = "Law", DisplayName = "Region" )
        hashed_string _regionID{};
        PROPERTY( Category = "Law", DisplayName = "Player Name" )
        hashed_string _playerName{};
        PROPERTY( Category = "Law", DisplayName = "Money", Min = 0 )
        int32 _startMoney{ 200 };

        PROPERTY( RuntimeState )
        int32 _bounty{ 0 };
        PROPERTY( RuntimeState )
        int32 _wantedLevel{ 0 };
        PROPERTY( RuntimeState )
        int32 _remainingDays{ 0 };
        PROPERTY( RuntimeState, DefaultName )
        hashed_string _custodyName{ "Free" };
        PROPERTY( RuntimeState )
        int32 _money{ 0 };
        PROPERTY( RuntimeState )
        int32 _captiveCount{ 0 }; ///< 마지막으로 손댄 감옥에 갇힌 수
        PROPERTY( RuntimeState )
        hashed_string _escortCell{}; ///< 압송해 가는 감옥(압송 중이 아니면 빈 이름)

        BoundAssetRef<LawCatalog> _pLawCatalog;
        PROPERTY( CustomState )
        unique_ptr<LawState> _pLaw; ///< 판을 열 때 카탈로그로 만든다
        PROPERTY( CustomState )
        unique_ptr<CustodyState> _pCustody; ///< 판을 열 때 카탈로그로 만든다
        PROPERTY( CustomState )
        Wallet _wallet;
        PROPERTY( Transient )
        vector<LawWitness> _listWitness; ///< 프레임마다 쓰는 목격 후보 버퍼(저장하지 않는다)
    };
} // namespace sw
