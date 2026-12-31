/**
 * @file BarkState.h
 * @brief 상황 대사(동행의 귀띔 · 적끼리의 외침)를 고르는 규칙과 그 대사 표(`*.barks.xml`)입니다. 대화창이 아닌 한 줄 외침이라 `DialogueRunnerComponent` 를 쓰지 않습니다.
 * @details 라스트 오브 어스의 상황 대사(barks)처럼 사건 이름으로 줄을 찾고, 줄마다 재사용 대기가 있으며, 말하는 중에는 더 높은 우선순위만 끊고 들어옵니다.
 *          줄마다 조건(`when`)과 말한 뒤의 동작(`then`)을 적습니다. 밸브의 응답 규칙처럼 같은 사건이면 조건이 붙은 더 좁은 줄이 일반 줄을 이기고, 말한 사실을 플래그에 적어 다음 줄을 바꿉니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

    /** @brief 대사 한 줄(데이터)입니다. */
    REFLECT()
    struct SW_GAME_API BarkLineDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _event{}; ///< 이 줄이 반응하는 사건
        PROPERTY( Meta = "Localizable" )
        hashed_string _speaker{};
        PROPERTY( Meta = "Localizable" )
        hashed_string _lineID{}; ///< 자막 · 음성을 찾는 id(자막이 그대로 현지화 키로 푼다)
        PROPERTY()
        int32 _priority{ 0 };
        PROPERTY( Units = s )
        Duration _cooldown{ Duration::fromSeconds( 8 ) };
        PROPERTY( Units = s )
        Duration _length{ Duration::fromSeconds( 2 ) };
        PROPERTY( Tooltip = "Condition this line needs (empty: always)" )
        string _when{};
        PROPERTY( Meta = "GameActionList", Tooltip = "Actions run when the line is spoken, separated by ';'" )
        string _then{};

        ConditionExpr          _condition{};  ///< `_when` 을 읽은 것
        vector<GameActionCall> _listAction{}; ///< `_then` 을 읽은 것

        /** @brief 줄 하나를 읽고 `when` · `then` 을 컴파일합니다. 틀린 식 · 모르는 동작 · 칸이 아닌 자식 원소가 있으면 false 입니다. */
        [[nodiscard]] bool load( const XMLNode& node, ValidationContext& context );
    };

    /** @class BarkState @brief 지금 말하는 줄과 줄마다의 재사용 대기입니다. 줄 표는 부르는 쪽이 든다. */
    class SW_GAME_API BarkState
    {
    public:
        // 액션 어드벤처의 싸움 · 탐험이 내는 대사 사건 이름(`BarkLineDef::_event`)입니다.
        static constexpr utf8 kEnemyAlertEvent[]   = "enemy_alert";   ///< 적이 플레이어를 알아챘다
        static constexpr utf8 kEnemyBodyEvent[]    = "enemy_body";    ///< 적이 쓰러진 동료를 봤다
        static constexpr utf8 kEnemyCallEvent[]    = "enemy_call";    ///< 동료가 부른 적이 깼다
        static constexpr utf8 kEnragedEvent[]      = "enraged";       ///< 플레이어가 분노를 켰다
        static constexpr utf8 kFinisherEvent[]     = "finisher";      ///< 처형했다
        static constexpr utf8 kAssistEvent[]       = "assist";        ///< 동행이 적을 붙잡았다
        static constexpr utf8 kPerfectCatchEvent[] = "perfect_catch"; ///< 돌아온 무기를 때맞춰 받았다
        static constexpr utf8 kPuzzleSolvedEvent[] = "puzzle_solved"; ///< 동행이 장치를 풀었다
        static constexpr utf8 kCollectibleEvent[]  = "collectible";   ///< 수집품을 주웠다

        BarkState();

        /**
         * @brief 줄 표 @p listLine 과 부르는 쪽이 내는 사건 @p listEvent 가 서로 맞는지 봅니다. 줄이 없는 사건과 아무도 내지 않는 사건의 줄마다 오류를 남기고 false 입니다.
         * @details 게임을 시작할 때 부른다. `request` 의 nullptr 는 재사용 대기와 구분되지 않아 틀린 이름을 알리지 못한다.
         */
        [[nodiscard]] static bool validateEvents( const vector<BarkLineDef>& listLine, vector_reference<const utf8* const> listEvent, const utf8* pOwnerName );
        /**
         * @brief 사건 @p eventName 에 맞는 줄을 말하고 그 줄의 동작(`then`)을 부릅니다.
         * @details 대기 중이 아니고 조건(`when`)이 @p context 에서 참인 줄 가운데 우선순위가 가장 높은 것, 같으면 조건이 있는 줄, 그것도 같으면 가장 오래 쉰 줄입니다.
         *          `then` 의 쓰기 칸(`GameFlagsWriteContextKey` 등)은 부르는 쪽이 문맥에 채웁니다. 확률 조건의 씨앗은 부른 번호와 줄 번호로 정합니다.
         * @return 말한 줄. 맞는 줄이 없거나 지금 말하는 줄이 같거나 높은 우선순위면 nullptr 입니다(동작도 부르지 않는다).
         */
        const BarkLineDef* request( const vector<BarkLineDef>& listLine, const hashed_string& eventName, const GameplayContext& context );
        void               advance( GameSeconds deltaTime );
        /** @brief 지금 말하는 줄의 id 입니다. 조용하면 빈 이름입니다. */
        hashed_string getSpeakingLineID() const { return _busy.isActive() ? _speakingLineID : hashed_string{}; }

    private:
        struct LineRecord
        {
            hashed_string _lineID{};
            Countdown     _cooldown{};
            uint32        _order{ 0 }; ///< 몇 번째로 말했는지(작을수록 오래 쉬었다)
        };

        const LineRecord* findRecord( const hashed_string& lineID ) const;

    private:
        vector<LineRecord> _listRecord;
        hashed_string      _speakingLineID;
        Countdown          _busy;
        int32              _speakingPriority;
        uint32             _count;
        uint32             _requestCount; ///< `request` 를 부른 번호(확률 조건의 씨앗)
    };

    /**
     * @class BarkCatalog
     * @brief 컴포넌트가 드는 대사 표입니다(`*.barks.xml`). 형식은 다음과 같습니다.
     * @code
     *     <BarkCatalog>
     *       <Line event="enemy_alert" speaker="Husk Soldier" lineID="There they are!" priority="3" cooldown="4" length="1.2"/>
     *       <Line event="enemy_alert" speaker="Husk Soldier" lineID="Them again!" priority="3" when="flag(metHusks)"/>
     *       <Line event="finisher" speaker="Companion" lineID="That was a bit much." then="flag.set(sawFinisher)"/>
     *     </BarkCatalog>
     * @endcode
     */
    class SW_GAME_API BarkCatalog : public XMLCatalog<BarkCatalog>
    {
        friend class XMLCatalog<BarkCatalog>;

    public:
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".barks.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `BarkState.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType{ "BarkCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        const vector<BarkLineDef>& getLines() const { return _listLine; }

    private:
        static constexpr const utf8* kXMLRootName = "BarkCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadLine( const XMLNode& node, ValidationContext& context );

    private:
        vector<BarkLineDef> _listLine{};
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, BarkCatalog );
} // namespace sw
