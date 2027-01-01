/**
 * @file NeedCatalog.h
 * @brief 생존 · 욕구 수치(허기 · 갈증 · 피로 · 수면 · 때 · 체온 · 정신력 · 기력)의 정의 표입니다. 감소 속도 · 단계별 효과 · 회복 수단이 데이터입니다.
 * @details 심즈의 욕구, 좀보이드의 무들, 레드 데드의 코어, 킹덤 컴의 영양 · 수면, 마인크래프트의 포만도는 모두 "0 ~ 최대인 수치 하나" 라 형식이 하나다.
 *          게임은 제 표에 적은 수치만 쓴다. 규칙 코드가 설정 값으로 표를 코드에서 만들 수도 있다(`addNeed` · `addAction`).
 *          시간 단위는 부르는 쪽이 정한다(서부: 게임 시간 1 시간, 정신력: 초). `rate` · `stress` · `drift` 는 그 단위당 양이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

    /** @brief 단계가 켜져 있는 동안의 배율 하나입니다(`<Modifier name="moveSpeed" value="0.7"/>`). 무엇에 곱할지는 읽는 게임이 정한다. */
    REFLECT()
    struct SW_GAME_API NeedModifierDef
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        hashed_string _name{};
        PROPERTY( Required, Min = 0.0 )
        float32 _value{ 1.0f };
    };

    /** @brief 단계가 켜져 있는 동안 다른 수치에 더하는 속도입니다(`<Drift need="mood" rate="-5"/>` — 지루함이 기분을, 과식이 체중을). */
    REFLECT()
    struct SW_GAME_API NeedDriftDef
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        hashed_string _need{};
        PROPERTY( Required )
        float32 _rate{ 0.0f }; ///< 시간 단위당. 음수면 줄인다
    };

    /** @brief 환경 값 하나가 수치를 깎는 속도입니다(`<Stress input="cold" rate="0.5"/>`). 음수면 채운다(모닥불 · 햇볕). */
    REFLECT()
    struct SW_GAME_API NeedStressDef
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        hashed_string _input{}; ///< `NeedSet::Environment` 의 이름(cold · heat · darkness …)
        PROPERTY( Required )
        float32 _rate{ 0.0f }; ///< 환경 값 1 당 시간 단위당 깎는 양
        PROPERTY()
        hashed_string _reducedBy{}; ///< 적으면 그 환경 값만큼 `_input` 을 먼저 줄인다(옷 보온 · 방수 · 방사능 차폐복). 0 아래로는 가지 않는다
    };

    /** @brief 수치의 비율 구간 하나의 효과입니다. 단계는 지금 값만으로 정해진다(따로 저장하지 않는다). */
    REFLECT()
    struct SW_GAME_API NeedLevelDef
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        hashed_string _id{};
        PROPERTY( Min = 0.0, Max = 1.0, Units = ratio )
        float32 _from{ 0.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Units = ratio )
        float32 _to{ 1.0f };
        PROPERTY()
        hashed_string _effect{}; ///< 이 구간에 있는 동안 거는 `AbilityEffect` id(없으면 비운다)

        PROPERTY( XMLForm = Repeated, Name = "Modifier" )
        vector<NeedModifierDef> _listModifier;
        PROPERTY( XMLForm = Repeated, Name = "Drift" )
        vector<NeedDriftDef> _listDrift;
    };

    /** @brief 수치 하나의 정의입니다. */
    REFLECT()
    struct SW_GAME_API NeedDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0.001 )
        float32 _max{ 100.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Units = ratio )
        float32 _startRatio{ 1.0f };
        PROPERTY()
        float32 _rate{ 0.0f }; ///< 시간 단위당 저절로 바뀌는 양. 음수면 준다(허기), 양수면 찬다(정신력)
        PROPERTY( Min = 0.0 )
        float32 _recoveryDelayUnits{ 0.0f }; ///< 마지막으로 깎인 뒤 저절로 차기까지의 시간 단위
        PROPERTY( Min = 0.0 )
        float32 _bufferMax{ 0.0f }; ///< 먼저 깎이는 여분(마인크래프트 포만도)의 최대
        PROPERTY( Min = 0.0 )
        float32 _exhaustRecover{ 0.0f }; ///< 0 보다 크면 값이 0 에 닿을 때 잠기고, 이 값까지 다시 차야 풀린다(탈진). 키트가 `isExhausted` 로 본다
        /** @brief 상처 · 감염처럼 가득 차 있으면 `rate` 가 멈추고, 한 번 깎인 뒤에만 진행합니다(치료 행동이 가득 채우면 멈춘다). */
        PROPERTY()
        bool _bProgressOnceHurt{ false };

        PROPERTY( XMLForm = Repeated, Name = "Stage" )
        vector<NeedLevelDef> _listStage;
        PROPERTY( XMLForm = Repeated, Name = "Stress" )
        vector<NeedStressDef> _listStress;
    };

    /** @brief 행동 하나가 바꾸는 수치 한 줄입니다. */
    REFLECT()
    struct SW_GAME_API NeedChangeDef
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        hashed_string _need{};
        PROPERTY()
        float32 _amount{ 0.0f }; ///< 양수면 채우고 음수면 깎는다(비용)
        PROPERTY( Min = 0.0 )
        float32 _buffer{ 0.0f };
    };

    /** @brief 수치를 바꾸는 행동(먹기 · 마시기 · 잠 · 목욕 · 모닥불 쬐기 · 도구 휘두르기)입니다. */
    REFLECT()
    struct SW_GAME_API NeedActionDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0.0 )
        float32 _spoilAfter{ 0.0f }; ///< 0 보다 크면 이 나이(시간 단위)를 넘긴 음식은 `spoiled` 행동이 된다
        PROPERTY()
        hashed_string _spoiled{};
        PROPERTY( Min = 0.0, Tooltip = "Time units an autonomous character spends on the action before it takes effect (0 = at once)" )
        float32 _timeUnits{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Autonomy divides the score of a station by (1 + this x distance in m); 0 keeps distance as the tie break only" )
        float32 _distanceFalloff{ 0.0f };
        PROPERTY( Tooltip = "Autonomy does the action at a Need Station only, never on the spot" )
        bool _bStationRequired{ false };

        PROPERTY( XMLForm = Repeated, Name = "Change" )
        vector<NeedChangeDef> _listChange;
    };

    /**
     * @brief 수치 비율이 정하는 몸 체형 채널 하나입니다(`<BodyChannel need="weight" channel="Body.Weight" atZero="-1" atOne="1" step="0.25"/>` — 체중이 체형을 바꾼다).
     * @details 값은 `step` 단위로 끊습니다. 값이 바뀔 때만 몸을 다시 조립하게 하려는 것입니다(레드 데드 리뎀션 2 도 체중 외형을 띄엄띄엄 갱신합니다).
     */
    REFLECT()
    struct SW_GAME_API NeedBodyChannelDef
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        hashed_string _need{};
        PROPERTY( Required )
        hashed_string _channel{};
        PROPERTY()
        float32 _atZero{ -1.0f };
        PROPERTY()
        float32 _atOne{ 1.0f };
        PROPERTY( Min = 0.001 )
        float32 _step{ 0.25f };

        /** @brief 수치 비율 @p ratio 일 때의 채널 값입니다. */
        float32 computeValue( float32 ratio ) const;
    };

    /**
     * @class NeedCatalog
     * @brief `<NeedCatalog><Need id exhaustRecover><Stage id from to effect><Modifier/><Drift/></Stage><Stress input rate/></Need><Action id><Change need amount buffer/></Action></NeedCatalog>`
     *        를 읽습니다. 이름이 겹치거나 없는 수치 · 행동을 가리키면 오류이고 파일째 읽지 않습니다.
     */
    class SW_GAME_API NeedCatalog : public XMLCatalog<NeedCatalog>
    {
        friend class XMLCatalog<NeedCatalog>;

    public:
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".needs.xml", AssetSuffixRole::Plain },
        };
        static constexpr AssetTypeDesc kAssetType{ "NeedCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        NeedCatalog();

        void clear();

        /** @brief 수치를 더합니다. 이름이 비었거나 겹치거나 값이 범위 밖이면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool addNeed( const NeedDef& def );

        const NeedDef*                    findNeed( const hashed_string& needID ) const;
        const NeedActionDef*              findAction( const hashed_string& actionID ) const;
        const vector<NeedDef>&            getNeeds() const { return _listNeed; }
        const vector<NeedActionDef>&      getActions() const { return _listAction; }
        const vector<NeedBodyChannelDef>& getBodyChannels() const { return _listBodyChannel; }

    private:
        static constexpr const utf8* kXMLRootName = "NeedCatalog";

        XMLElementReadResult loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool   loadNeed( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool   loadAction( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool   loadBodyChannel( const XMLNode& node, ValidationContext& context );
        const utf8*          findProblem( const NeedDef& def ) const;
        const utf8*          findProblem( const NeedActionDef& def ) const;

    private:
        vector<NeedDef>            _listNeed;   ///< 적은 순서
        vector<NeedActionDef>      _listAction; ///< 적은 순서
        vector<NeedBodyChannelDef> _listBodyChannel;
    };

    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, NeedCatalog );
} // namespace sw
