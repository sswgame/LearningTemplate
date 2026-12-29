/**
 * @file AssetTags.h
 * @brief 에셋 조건(`_when`)이 묻는 문맥 태그입니다. 태그는 `축.값`(`platform.windows` · `quality.low` · `layer.Winter`)이고, 축마다 정해지는 때(쿠킹 · 로드)가 다릅니다.
 * @details 조건식은 행동 트리 · 스케줄과 같은 `ConditionExpr` 이고 그냥 이름은 태그 조건(`assetTag`)으로 간다 — `<_when _if="quality.low || platform.linux" …/>`.
 *          축은 코드 표 하나다. 축마다 값을 넣는 코드(엔진 기동 · 사용자 설정 핸들러 · 현지화 · 데이터 레이어)가 따로 있어 데이터로 늘어나는 정책이 아니기 때문이다(값은 데이터다).
 *          - 쿠킹 축(`platform` · `target`): 쿠커가 펼쳐 쿠킹본에 남지 않는다. 런타임도 같은 값을 들고 있어(엔진 기동이 넣는다) 남은 식도 쿠커와 같은 답을 낸다.
 *          - 로드 축(`quality` · `locale` · `region` · `layer` · `feature` · `flag`): 쿠킹본에 `_when` 이 남고 읽을 때 정한다. 값이 바뀌면 그 태그를 읽은 에셋을 다시 읽는다(`AssetComposition`).
 *          값은 엔진에 하나다. 공유 캐시의 열쇠가 경로뿐이라 문맥이 둘이면 같은 경로가 두 결과를 가져야 한다(`docs/agents/DataInheritance.md` 조건 절의 한계, 몇 축만 바꿔 끼운 미리보기 합성 `AssetComposeContext::withTagOverride` 만 예외다). 주인은 코어 범위의 콘텐츠 루트
 *          (`ContentRootSubsystem`)이고 엔진 코드는 `engine::EngineScopeUtil::getSubsystem<AssetTags>()` 로, 서비스 표가 서기 전의 기동 코드는 콘텐츠 루트 서브시스템(`Engine::initialize` 의 지역값)으로 닿는다.
 *
 *          언리얼은 플랫폼 ini 층과 Device Profile(쿠킹 · 실행 때 CVar 를 고른다), Godot 은 기능 태그(`feature tag`)로 프로젝트 설정 칸을 `칸.태그` 로 덮고,
 *          유니티는 플랫폼별 임포트 설정이 쿠킹 축만 갖는다(모두 기억에 의존). 여기는 Godot 처럼 태그 집합 하나에 묻되, 언리얼처럼 쿠킹 축과 실행 축을 나눠 쿠킹 축은 쿠킹본에서 지운다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Gameplay/Behavior/ConditionExpr.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 축의 값이 정해지는 때입니다. */
    ENUM()
    enum class AssetTagTiming : uint8
    {
        Cook, ///< 쿠킹 때 정한다 — 쿠커가 펼치고, 런타임도 같은 값을 든다
        Load, ///< 읽을 때 정한다 — 쿠킹본에 남고, 바뀌면 다시 읽는다
    };

    /** @brief 축 하나가 값을 몇 개 드는가입니다. */
    ENUM()
    enum class AssetTagArity : uint8
    {
        Single, ///< 값 하나(`quality.low` 와 `quality.high` 는 함께 켜지지 않는다)
        Multi,  ///< 값 여럿(켜진 데이터 레이어 · 기능 태그)
    };

    /** @brief 축의 값이 플레이어마다 달라도 되는가입니다(접속 합성 대조가 본다). */
    ENUM()
    enum class AssetTagScope : uint8
    {
        Shared,    ///< 모두 같아야 한다 — 다르면 판정이 어긋난다
        PerClient, ///< 사용자 설정이다(품질 · 언어) — 달라도 대조하지 않는다. 판정 값은 이 축에 기대지 않는다
    };

    /** @brief 축 하나의 정의입니다(`AssetTags::findAxis`). */
    struct AssetTagAxis
    {
        const utf8*        _pName;
        AssetTagTiming     _timing;
        AssetTagArity      _arity;
        const utf8* const* _ppValue;    ///< 닫힌 값 목록(nullptr 이면 값은 데이터가 정한다 — 품질 이름은 설정 스키마가 낸다)
        uint32             _valueCount; ///< `_ppValue` 의 수
        AssetTagScope      _scope;      ///< 플레이어마다 달라도 되는가
    };

    /**
     * @class AssetTagSet
     * @brief 켜진 태그(`축.값`)의 정렬된 집합입니다. 값으로 복사해 넘깁니다(태그는 한 자릿수다).
     */
    class SW_API AssetTagSet
    {
    public:
        AssetTagSet();

        /** @brief @p tag 가 켜져 있으면 true 입니다. */
        [[nodiscard]] bool contains( string_view tag ) const;
        /** @brief 축 @p axisName 의 값 @p value 가 켜져 있으면 true 입니다. */
        [[nodiscard]] bool contains( string_view axisName, string_view value ) const;
        /** @brief @p tag 를 켭니다. 이미 있으면 그대로입니다. */
        void add( string_view tag );
        /** @brief 축 @p axisName 의 값 @p value 를 켭니다. 이미 있으면 그대로입니다. */
        void add( string_view axisName, string_view value );
        /** @brief @p tag 를 끕니다. */
        void remove( string_view tag );
        /** @brief 축 @p axisName 의 태그를 모두 끕니다. */
        void removeAxis( string_view axisName );
        /**
         * @brief @p overrideTags 의 태그마다 그 축의 태그를 끄고 그 태그를 켭니다(값 하나 축을 바꿔 끼운다).
         * @details 미리보기 문맥(에디터 UI 미리보기의 기기 견본)이 엔진 값에서 몇 축만 바꿔 합칠 때 쓴다(`AssetComposeContext::withTagOverride`).
         */
        void overrideAxes( const AssetTagSet& overrideTags );
        /** @brief 켜진 태그가 모두 같으면 true 입니다. */
        bool operator==( const AssetTagSet& other ) const;
        bool operator!=( const AssetTagSet& other ) const { return ( *this == other ) == false; }
        /** @brief 켜진 태그입니다(이름 순). */
        const vector<string>& getTags() const;

    private:
        friend class AssetTags; ///< `capture` 만 `_bCaptured` 를 켠다

        vector<string> _listTag;
        uint8          _bCaptured : 1; ///< 엔진 태그를 뜬 사본이다. 여기에 묻는 것은 읽기 기록(`AssetReadTrace`)에 남는다
    };

    /** @brief 조건 문맥(`GameplayContext`)에서 태그 조건이 읽는 칸입니다. */
    struct AssetTagSlot
    {
        using Type                      = const AssetTagSet;
        static constexpr uint32 kSlotID = ByteOrderCodec::makeFourCC( "RTAG" );
    };

    class SerializeContext;

    /**
     * @class AssetTagName
     * @brief 태그 조건(`assetTag`)의 인자 칸 하나입니다(`축.값`). 값은 `AssetTags::resolveTag` 만 만들어, 모르는 축 · 닫힌 목록 밖의 값은 칸을 읽을 때 오류다.
     * @details 축 · 값 대조를 칸 형식이 맡는다(플래그 칸 `FlagName` 이 선언 표와 대조하는 것과 같은 자리). 컴파일한 식을 다시 훑어 인자를 대조하지 않는다.
     */
    class SW_API AssetTagName
    {
    public:
        static constexpr const utf8* kTypeName = "AssetTagName"; ///< 리플렉션 형식 이름(직렬화 처리기가 이 이름으로 등록된다)

        AssetTagName() = default;

        /** @brief 태그 글(`축.값`)입니다. 빈 칸이면 빈 글이다. */
        const string& getTag() const { return _tag; }
        /** @brief 태그의 축입니다. 빈 칸이면 nullptr 이다. */
        const AssetTagAxis* getAxis() const { return _pAxis; }

    private:
        friend class AssetTags;        ///< 값은 축 표를 보는 `resolveTag` 만 짓는다
        friend class SerializeContext; ///< 글 처리기(`registerTextValue`)가 `toText` · `assign` 으로 읽고 쓴다

        /** @brief 저장 글(`축.값`)입니다. */
        [[nodiscard]] string toText() const { return _tag; }
        /** @brief @p other 와 저장 글이 같은지입니다. */
        [[nodiscard]] bool hasSameText( const AssetTagName& other ) const { return _tag == other._tag; }
        /** @brief 저장 글을 `AssetTags::resolveTag` 로 풀어 넣습니다. 빈 글은 칸을 비운다 — 필수 칸이면 그 구조체의 읽기가 오류로 알린다. 틀리면 까닭을 오류 로그(`AssetTags.InvalidTag`)로 남기고 false 이며 값은 그대로다. */
        [[nodiscard]] bool assign( string_view text );

        AssetTagName( string_view tag, const AssetTagAxis& axis )
            : _tag{ tag }
            , _pAxis{ &axis }
        {
        }

    private:
        string              _tag{};
        const AssetTagAxis* _pAxis{ nullptr };
    };

    /** @brief 태그 조건 `assetTag( 축.값 )` 의 칸입니다. 그냥 이름(`quality.low`)도 이 칸으로 읽는다. */
    REFLECT()
    struct SW_API AssetTagArgument
    {
        REFLECT_BODY();

        PROPERTY( Required )
        AssetTagName _tag{};
    };

    /** @brief 컴파일한 에셋 조건 하나입니다(`AssetTags::compileTest`). */
    struct SW_API AssetTagTest
    {
        ConditionExpr  _expr{};                         ///< 컴파일한 식
        vector<string> _listLoadTag{};                  ///< 식이 묻는 로드 축 태그(다시 읽기 · 접속 대조가 쓴다)
        AssetTagTiming _timing{ AssetTagTiming::Cook }; ///< 묻는 태그가 모두 쿠킹 축이면 `Cook`

        /** @brief @p tags 로 평가합니다. */
        [[nodiscard]] bool evaluate( const AssetTagSet& tags ) const;
    };

    class AssetComposition;

    /**
     * @class AssetTags
     * @brief 엔진의 태그 값과 축 표입니다. 넣는 쪽은 게임 스레드, 읽는 쪽은 로드 워커라 잠금으로 지킵니다. 값이 바뀌면 그 태그에 기댄 에셋을 다시 읽기 기록(`AssetComposition`)에 알립니다.
     * @details 예전에는 함수 정적 상태(감춘 싱글턴)였다 — 엔진을 다시 세워도 남고 테스트가 서로 섞였다. 축 표 · 조건 컴파일처럼 상태가 없는 것만 정적이다.
     */
    class SW_API AssetTags final
    {
    public:
        static constexpr const utf8* kConditionName = "assetTag"; ///< 그냥 이름을 받는 조건. 축 · 값은 인자 칸(`AssetTagName`)이 읽을 때 대조한다
        static constexpr utf8        kSeparator     = '.';        ///< 축과 값을 가른다

        // 코드가 값을 넣거나 묻는 축과 그 닫힌 값이다. 데이터만 쓰는 축(`region` · `flag` …)의 이름은 축 표에만 있다.
        static constexpr const utf8* kPlatformAxis         = "platform";    ///< 값은 `build::kArrPlatformID`
        static constexpr const utf8* kTargetAxis           = "target";      ///< 값은 `kClientTarget` · `kServerTarget`
        static constexpr const utf8* kLocaleAxis           = "locale";      ///< 값은 현지화의 지금 언어
        static constexpr const utf8* kLayerAxis            = "layer";       ///< 값은 켜진 씬 데이터 레이어
        static constexpr const utf8* kScreenAxis           = "screen";      ///< 값은 `kRegularScreen` · `kCompactScreen`
        static constexpr const utf8* kOrientationAxis      = "orientation"; ///< 값은 `kLandscapeOrientation` · `kPortraitOrientation`
        static constexpr const utf8* kClientTarget         = "client";
        static constexpr const utf8* kServerTarget         = "server";
        static constexpr const utf8* kRegularScreen        = "regular";
        static constexpr const utf8* kCompactScreen        = "compact";
        static constexpr const utf8* kLandscapeOrientation = "landscape";
        static constexpr const utf8* kPortraitOrientation  = "portrait";

        /** @brief @p composition 은 같은 주인(콘텐츠 루트)이 든 다시 읽기 기록이다(이것보다 먼저 서고 나중에 사라진다). */
        explicit AssetTags( AssetComposition& composition );
        ~AssetTags();

        AssetTags( const AssetTags& )            = delete;
        AssetTags& operator=( const AssetTags& ) = delete;

        /** @brief 이름이 @p axisName 인 축입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] static const AssetTagAxis* findAxis( string_view axisName );
        /** @brief 태그 @p tag(`축.값`)의 축입니다. 모양이 틀렸거나 모르는 축이면 nullptr 입니다. */
        [[nodiscard]] static const AssetTagAxis* findAxisOfTag( string_view tag );
        /** @brief 축 이름을 표 순서대로 뒤에 붙입니다(오류 문장 · 편집기 목록). */
        static void collectAxisNames( vector<string>& outListName );
        /** @brief 태그 글 @p tag(`축.값`)를 태그 칸 값으로 풉니다. 모양이 틀렸거나 모르는 축 · 닫힌 목록 밖의 값이면 그 까닭입니다. */
        [[nodiscard]] static expected<AssetTagName> resolveTag( string_view tag );

        /**
         * @brief 값 하나 축 @p axisName 의 값을 @p value 로 바꿉니다. 빈 값은 끕니다.
         * @return 모르는 축 · 여러 값 축 · 닫힌 목록에 없는 값이면 오류를 남기고 false 입니다(값을 바꾸지 않는다).
         */
        [[nodiscard]] bool setAxisValue( string_view axisName, string_view value );
        /** @brief 여러 값 축 @p axisName 의 값을 @p listValue 로 바꿉니다. 틀리면 `setAxisValue` 처럼 false 입니다. */
        [[nodiscard]] bool setAxisValues( string_view axisName, const vector<string>& listValue );
        /**
         * @brief 여러 값 축 @p axisName 에 값 @p listValue 를 더합니다. 돌려준 구독을 든 동안 켜지고, 구독이 사라지면 그 몫만 꺼집니다.
         * @details 주인이 여럿인 축(씬마다의 데이터 레이어)의 길이다 — 켜진 태그는 넣어 둔 값과 살아 있는 몫의 합집합이라, 한 주인이 사라져도 남의 몫이 꺼지지 않는다.
         *          로드 워커의 씬도 부른다(몫은 잠금이 지킨다).
         * @return 모르는 축 · 값 하나 축 · 틀린 값이면 오류를 남기고 빈 구독입니다. 빈 목록도 빈 구독입니다.
         */
        [[nodiscard]] Subscription addAxisValues( string_view axisName, const vector<string>& listValue );
        /** @brief 여러 값 축 @p axisName 의 값 @p value 를 켜거나 끕니다. 틀리면 `setAxisValue` 처럼 false 입니다. */
        [[nodiscard]] bool setTagActive( string_view axisName, string_view value, bool bActive );
        /**
         * @brief 값 하나 축들의 값을 한 번에 바꿉니다 — @p tags 의 태그(`축.값`)마다 그 축을 그 값으로 둡니다(알림은 한 번).
         * @return 모양이 틀렸거나 · 모르는 축 · 여러 값 축 · 닫힌 목록 밖의 값이면 오류를 남기고 false 입니다(값을 바꾸지 않는다).
         */
        [[nodiscard]] bool setAxisTags( const AssetTagSet& tags );
        /** @brief 지금 켜진 태그의 사본입니다. 태그를 읽는 길은 이것 하나라, 이 사본(과 그 복사본)에 묻는 태그가 읽기 기록에 남는다(`AssetReadTrace::recordContextRead`). */
        [[nodiscard]] AssetTagSet capture() const;
        /** @brief 지금 켜진 태그에 @p overrideTags 의 축을 바꿔 끼운 사본입니다(`AssetTagSet::overrideAxes`). 엔진 값은 그대로입니다. */
        [[nodiscard]] AssetTagSet captureWith( const AssetTagSet& overrideTags ) const;
        /** @brief 태그 집합을 통째로 바꾸고 앞의 것을 돌려줍니다. 테스트가 문맥을 세우고 되돌릴 때 씁니다 — 바뀐 태그를 쓴 에셋은 다시 읽을 목록에 오른다. */
        AssetTagSet exchange( const AssetTagSet& tags );

        /**
         * @brief `_if` 글을 컴파일합니다. 그냥 이름은 태그이고, 태그 조건 말고 다른 조건(`flag` · `chance`)을 부르거나 모르는 축 · 닫힌 목록 밖의 값을 쓰면 오류입니다.
         * @details 게임 상태 조건을 막는 까닭: 에셋 문맥에는 게임 세계 칸이 없어 "모름" 으로 늘 거짓이 된다. 게임 플래그는 `flag` 축 태그로 넣는다(게임 코드가 `setTagActive`).
         *          다른 조건은 이름 표(`ConditionNameResolver::only`)가, 축 · 값은 인자 칸(`AssetTagName`)이 컴파일하며 막는다.
         * @return 틀리면 까닭을 오류 로그(`AssetCondition.Invalid` · `AssetCondition.Invalid2`)로 남기고 false 입니다.
         */
        [[nodiscard]] static bool compileTest( string_view text, string_view sourceName, AssetTagTest& outTest );

    private:
        /** @brief 더한 값 하나입니다(`addAxisValues` 의 구독이 소유한다). */
        struct Contribution
        {
            uint64         _id{ 0 };
            vector<string> _listTag{}; ///< `축.값`
        };

        /** @brief 더한 몫의 구독 @p id 가 풀렸습니다. 그 몫을 빼고 바뀐 태그를 알립니다(로드 워커에서도 온다). */
        void releaseContribution( uint64 id );
        /**
         * @brief 넣어 둔 태그(더한 몫은 빼고)를 잠금 안에서 @p mutate(`void( AssetTagSet& stored )`)로 고치고, 바뀐 태그를 잠금 밖에서 다시 읽기 기록에 알립니다(기록은 자기 잠금이 있다).
         * @details 사본을 떠 밖에서 고쳐 다시 넣으면 두 쓰기가 겹칠 때 뒤 쓰기가 앞 쓰기를 덮는다. 읽고 고치고 넣기를 한 잠금 안에서 한다. 정의는 .cpp 에 있고 그 안에서만 부른다.
         */
        template <typename TMutate>
        void mutateStored( const TMutate& mutate );
        /** @brief 켜진 태그(`_tags`)를 넣어 둔 태그와 더한 몫의 합집합으로 다시 만들고 바뀐 태그를 돌려줍니다. */
        [[nodiscard]] vector<string> rebuildTags() SW_REQUIRES_LOCK( _mutex );

    private:
        AssetComposition&                                              _composition;
        mutable mutex                                                  _mutex;
        AssetTagSet _storedTags                                        SW_GUARDED_BY( _mutex ); ///< 넣어 둔 태그(`set*` · `exchange`)
        vector<Contribution> _listContribution                         SW_GUARDED_BY( _mutex ); ///< 더한 몫(`addAxisValues`)
        AssetTagSet _tags                                              SW_GUARDED_BY( _mutex ); ///< 켜진 태그 — 위 둘의 합집합
        IDAllocator<uint64> _contributionIDAllocator                   SW_GUARDED_BY( _mutex );
        unique_ptr<SubscriptionSourceOf<SubscriptionListImpl<uint64>>> _pSubscriptions; ///< 더한 몫의 구독 목록(`SubscriptionList<>`). 맨 끝 — 먼저 닫혀 진행 중인 해제를 기다린 뒤 위 멤버가 사라진다

        SW_SUBSYSTEM_SLOT( AssetTags, Required, GameVisible );
    };
} // namespace sw
