/**
 * @file PlayerStats.h
 * @brief 로컬 통계입니다. 통계 정의는 데이터(카운터, 최대, 최소, 시간)로 두고, 값은 프로필마다 저장하며, 바뀌면 알립니다. 업적의 바탕이 되며 Steam Stats 에 해당합니다.
 * @details 업적 정의도 같은 파일에 둡니다(`<Achievement id><Condition statID threshold/></Achievement>`) — 스팀 앱 설정의 "Stats & Achievements" 가 한 표인 것과 같다. 푸는 일은 `AchievementTracker` 가 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Rendering/Graphics/Texture/Texture2DAssetKind.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class Texture2D;
    class XMLNode;

    /** @brief 통계가 값을 받는 방법입니다. 데이터(`kind`)에는 이름 그대로 적습니다. */
    ENUM()
    enum class StatKind : uint8
    {
        Counter = 0, ///< 더하기만 한다(처치 수, 걸음 수). 줄지 않는다
        Max,         ///< 가장 큰 값을 남긴다(최고 점수, 최대 콤보)
        Min,         ///< 가장 작은 값을 남긴다(최단 기록). 아직 없으면 첫 값을 그대로 쓴다
        Time         ///< 초를 더한다(플레이 시간, 그 무기를 든 시간)
    };

    /** @brief 통계 하나의 정의입니다. */
    REFLECT()
    struct SW_GAME_API StatDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{}; ///< 표시 이름(없으면 id)
        PROPERTY( Name = "max", Min = 0.0 )
        float64 _maxValue{ 0.0 }; ///< 0 보다 크면 값의 상한이다. 카운터가 넘치지 않게 하며, Steam 의 maxchange 에 해당한다
        PROPERTY()
        StatKind _kind{ StatKind::Counter };
    };
} // namespace sw

namespace sw
{
    /** @brief 업적을 푸는 조건 하나(`<Condition statID threshold>`)입니다. */
    REFLECT()
    struct SW_GAME_API AchievementCondition
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _statID{}; ///< 문턱을 보는 통계 id
        PROPERTY( Min = 0.0 )
        float64 _threshold{ 0.0 };
    };

    /**
     * @brief 업적 하나의 정의입니다. 조건(`<Condition>` 1 개 이상)의 통계가 모두 문턱에 닿으면 풀립니다.
     * @details 최소 통계(최단 기록)는 값이 문턱 이하가 되면, 그 밖은 문턱 이상이 되면 풀리고, 기록이 없는 통계는 닿지 않은 것이다. 통계는 같은 카탈로그에 있어야
     *          한다(`AchievementTracker::validate` 가 본다). 단계 업적은 `previous` 가 앞 단계를 가리키고 그것이 풀린 뒤에만 풀린다(스팀 · 플레이 게임즈의 단계형 업적).
     */
    REFLECT()
    struct SW_GAME_API AchievementDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{}; ///< 표시 이름(없으면 id)
        PROPERTY()
        string _description{};
        PROPERTY()
        AssetRef<Texture2D> _icon{}; ///< 목록 화면의 그림(없으면 그림 없이)
        PROPERTY( Name = "hidden" )
        bool _bHidden{ false }; ///< 풀기 전에는 이름 · 설명을 감춘다(스팀의 hidden achievement)
        PROPERTY( Name = "previous" )
        hashed_string _previousID{}; ///< 이 업적이 이어받는 앞 단계(없으면 빈 값)
        PROPERTY()
        hashed_string _rewardItem{}; ///< 게임 안 보상 아이템 id(없으면 보상 없음)
        PROPERTY( Min = 1 )
        int32 _rewardCount{ 1 };

        vector<AchievementCondition> _listCondition{}; ///< 자식 `<Condition>`
    };
} // namespace sw

namespace sw
{
    /** @brief 값이 바뀐 변화 하나입니다. `PlayerStats` 가 알립니다. */
    struct StatChange
    {
        hashed_string _id{};
        float64       _oldValue{ 0.0 };
        float64       _newValue{ 0.0 };
        StatKind      _kind{ StatKind::Counter };
    };
} // namespace sw

namespace sw
{
    /**
     * @class StatCatalog
     * @brief `<StatCatalog><Stat id="enemies_killed" kind="Counter" name="Enemies" max="1000000"/><Achievement id="first_blood"><Condition statID="enemies_killed" threshold="1"/></Achievement>…</StatCatalog>` 를 읽습니다.
     * @details 알 수 없는 `kind` 는 오류이고 그 정의는 뺍니다. 통계 · 업적의 id 가 겹치면 오류이고 파일째 거절합니다(`GameDataXML::addUnique`).
     */
    class SW_GAME_API StatCatalog : public XMLCatalog<StatCatalog>
    {
        friend class XMLCatalog<StatCatalog>;

    public:
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<StatCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".stats.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `PlayerStats.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDef kAssetType{ "StatCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        StatCatalog();

        const StatDef*         findStat( const hashed_string& id ) const { return _statCatalog.find( id ); }
        const vector<StatDef>& getStats() const { return _statCatalog.getAll(); }

        const AchievementDef*         findAchievement( const hashed_string& id ) const { return _achievementCatalog.find( id ); }
        const vector<AchievementDef>& getAchievements() const { return _achievementCatalog.getAll(); }

    private:
        static constexpr const utf8* kXMLRootName = "StatCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadStat( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadAchievement( const XMLNode& node, ValidationContext& context );

    private:
        GameCatalog<StatDef>        _statCatalog;
        GameCatalog<AchievementDef> _achievementCatalog;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<StatCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, StatCatalog );
} // namespace sw

namespace sw
{
    /**
     * @class PlayerStats
     * @brief 프로필 하나의 통계 값입니다. 정의는 카탈로그가 주며 소유하지 않고 참조만 합니다. 값은 id 로 보관합니다.
     * @details - 값은 `increment`(카운터), `submit`(최대와 최소로, 기록이 좋아질 때만 바뀜), `addTime`(시간)으로 바꾼다. 정의와 다른 종류로 부르면 경고를 남기고 무시한다.
     *            Steam 이 INT 통계에 FLOAT 를 넣으면 거절하는 것과 같다. 알 수 없는 id 도 경고를 남기고 무시한다.
     *          - 값이 실제로 바뀌면 등록한 듣는 쪽마다 `StatChange` 를 넘긴다. 업적, UI, 텔레메트리가 여기에 연결된다.
     *          - 저장은 프로필과 함께 한다(`PlayerStatsSubsystem` 의 상태 바이트). `writeState` 와 `readState` 는 id 이름으로 쓰므로 정의 순서가 바뀌어도 맞고, 없어진 정의의 값은 경고를 남기고 버린다.
     *            읽기는 알림을 내지 않는다.
     *          Steam 의 `ISteamUserStats`(INT, FLOAT, 최대 변화량), 언리얼 Online Stats, 유니티 게임 서비스 통계의 로컬 버전이다. 서버 동기화와 평균 비율은 없다.
     */
    class SW_GAME_API PlayerStats
    {
    public:
        using ChangeDelegate = Delegate<void( const StatChange& change )>;

        /**
         * @brief 카탈로그로 만듭니다. 소유하지 않고 참조만 하므로 이 객체보다 오래 살아 있어야 하고, 값은 비어 있습니다.
         * @details 기본 생성자가 없다: 카탈로그 없는 통계를 형식으로 만들 수 없으므로 메서드가 널을 검사하지 않는다. 다시 읽힌 카탈로그는 새로 만들어 따른다(`PlayerStatsSubsystem::openCatalog`).
         */
        explicit PlayerStats( const StatCatalog& catalog );
        PlayerStats( const PlayerStats& )            = delete;
        PlayerStats& operator=( const PlayerStats& ) = delete;

        /** @brief 카운터에 @p amount 를 더합니다. 0 이상이어야 하며, 값이 바뀌었으면 true 입니다. */
        bool increment( const hashed_string& id, int64 amount = 1 );
        /** @brief 최대나 최소 통계에 값을 제출합니다. 기록이 좋아질 때만 바뀌며, 바뀌었으면 true 입니다. */
        [[nodiscard]] bool submit( const hashed_string& id, float64 value );
        /** @brief 시간 통계에 @p seconds 를 더합니다. 0 이상이어야 하며, 값이 바뀌었으면 true 입니다. */
        bool addTime( const hashed_string& id, float64 seconds );

        /** @brief 통계 값입니다. 아직 없으면 0 입니다. 최소 통계의 첫 값 전이거나 알 수 없는 id 가 해당합니다. */
        float64 getValue( const hashed_string& id ) const;
        int64   getCount( const hashed_string& id ) const { return toCount( getValue( id ) ); }
        /** @brief 통계 값을 정수(카운터 표시 · 플랫폼 정수 통계)로 바꿉니다. int64 로 적을 수 없는 큰 값(`submit` 의 기록 · 읽은 값)은 그 끝에서 자른다 — 그대로 바꾸면 정의되지 않은 동작이다. */
        static int64 toCount( float64 value );
        /** @brief 값이 한 번이라도 들어왔으면 true 입니다. 최소 통계에서는 0 과 "없음" 이 다르기 때문에 필요합니다. */
        bool hasValue( const hashed_string& id ) const;
        /** @brief 모든 값을 지웁니다. 알림은 내지 않으며, 프로필을 새로 만들 때 씁니다. */
        void reset();

        /** @brief 값이 바뀔 때 호출할 델리게이트를 등록하고 그 구독을 돌려줍니다. 구독이 사라지면 뗍니다. */
        [[nodiscard]] Subscription registerChangeListener( const ChangeDelegate& listener );

        /** @brief `writeState` 가 쓴 바이트로 상태를 복원합니다. 데이터가 깨졌으면 false 를 반환하고 상태는 바뀌지 않습니다. 카탈로그에 없는 id 의 값은 경고를 남기고 버립니다. */
        SW_DECLARE_STATE_IO_IN_PLACE();

    private:
        /** @brief 값이 있으면 그 주소, 없으면 nullptr 입니다(`hasValue` + `getValue` 의 이중 조회를 한 번으로). */
        const float64* findValue( const hashed_string& id ) const;
        /** @brief 정의를 찾고 종류를 확인합니다. 맞지 않으면 경고를 남기고 nullptr 를 반환합니다. */
        const StatDef* findDefForUse( const hashed_string& id, StatKind expectedKind, StatKind alternateKind ) const;
        /** @brief 값을 바꾸고(상한 적용) 바뀌었으면 알립니다. */
        [[nodiscard]] bool applyValue( const StatDef& def, float64 newValue );

    private:
        const StatCatalog&                           _catalog;
        unordered_map<hashed_string, float64>        _mapValue;
        MulticastDelegate<void( const StatChange& )> _changedMulticast; ///< 값이 바뀐 것을 듣는 쪽(구독이 소유)
    };
} // namespace sw
