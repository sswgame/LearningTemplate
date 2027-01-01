/**
 * @file AnimationNotifyCatalog.h
 * @brief 애니메이션 알림 테이블(`*.notifies.xml`)입니다. 클립의 알림 이름에서 처리기(이름으로 고름)와 인자로 가는 매핑을 담습니다. 처리기 레지스트리와 처리기 인터페이스도 여기에 있습니다.
 * @details 클립은 알림의 이름, 시각, 길이만 가진다(임포트 옆 데이터 `<모델>.clips.json`). 그 이름이 무엇을 하는지(발소리, 이펙트, 칼 궤적 판정,
 *          카메라 흔들림, 게임플레이 이벤트, 모션 워핑 창)는 캐릭터마다 이 테이블의 한 항목이 정하고, 코드에는 처리기 종류만 있다(언리얼의 AnimationNotify 클래스,
 *          유니티의 Animation Event 함수 이름에 해당한다). 모르는 처리기나 인자, 숫자가 아닌 값, 겹친 알림 이름은 읽기 오류다.
 *          `when="tag(State.Wet)"` 는 그 알림을 조건식(`ConditionExpr`)이 참일 때만 처리기에 보낸다(비면 늘).
 *          `<FootContact>` 는 그 알림을 클립 대신 발 닿음 감지(`AnimationFootContactDef`, 3D 만)가 내게 한다. 없는 알림 이름, 겹친 알림, 높이 순서가 틀린 값은 읽기 오류다.
 *          @code
 *          <AnimationNotifies>
 *            <Notify name="FootL" handler="Footstep" socket="foot.l" distance="0.4"/>
 *            <Notify name="Swing" handler="HitWindow" socketA="handslot.r" socketB="SwordTip" radius="0.05" damage="10" impulse="40"/>
 *            <Notify name="Impact" handler="CameraShake" amplitude="0.05" duration="0.25"/>
 *            <Notify name="Taunt" handler="AbilityEvent" event="Taunted"/>
 *            <FootContact notify="FootL" bone="foot.l" contact_height="0.05" release_height="0.12" max_vertical_speed="0.6"/>
 *          </AnimationNotifies>
 *          @endcode
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/World/Character/Hit/MeleeHit.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AnimationFiredNotify;
    enum class AnimationNotifyPhase : uint8;

    /**
     * @struct AnimationFootContactDef
     * @brief 발 하나의 닿음 감지 데이터입니다. 알림 테이블 `<FootContact notify="FootL" bone="foot.l" contact_height="0.05" release_height="0.12" max_vertical_speed="0.6"/>` 한 줄입니다.
     * @details 모든 필드가 필수다. `release_height` 는 `contact_height` 보다 커야 한다(그 사이가 떨림을 막는 간격이다).
     *          `notify` 는 같은 테이블의 `<Notify>` 이름이어야 하고, 그 이름의 알림은 감지만 낸다 — 클립에 같은 이름의 알림이 있어도 처리하지 않는다(출처는 하나).
     */
    REFLECT()
    struct SW_API AnimationFootContactDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _notify{};
        PROPERTY( Required )
        hashed_string _bone{};
        PROPERTY( Name = "contact_height", Required, Units = m )
        float32 _contactHeight{ 0.0f }; ///< 이 높이(m) 이하로 내려오면 닿을 수 있다
        PROPERTY( Name = "release_height", Required, Units = m )
        float32 _releaseHeight{ 0.0f }; ///< 이 높이(m) 위로 올라가야 다음 닿음을 받는다
        PROPERTY( Name = "max_vertical_speed", Required, Min = 0.0001, Units = "m/s" )
        float32 _maxVerticalSpeed{ 0.0f }; ///< 세로 속도(m/s)가 이 값 이하일 때 닿았다고 본다
    };

    /**
     * @class AnimationFootContactTracker
     * @brief 발 하나의 닿음 상태입니다. 들린 발이 `contact_height` 아래로 내려와 세로 속도가 `max_vertical_speed` 이하가 되는 프레임에 한 번 닿음을 냅니다.
     * @details 닿은 뒤에는 `release_height` 위로 올라가야 다시 낼 수 있다. 첫 프레임은 기록만 하고 내지 않는다(땅에 선 채 시작하면 그 발은 이미 디딘 것이다).
     */
    class SW_API AnimationFootContactTracker
    {
    public:
        AnimationFootContactTracker();

        /** @brief 이번 프레임의 발 높이(m)를 넣습니다. 이번에 닿았으면 true 입니다. @p deltaSeconds 가 0 이하면 아무것도 하지 않습니다. */
        bool update( const AnimationFootContactDef& def, float32 footHeight, float32 deltaSeconds );
        /** @brief 발 본을 못 찾았다는 오류를 이미 냈는지 반환합니다(프레임마다 같은 오류를 내지 않게 합니다). */
        bool isMissingBoneReported() const { return _bMissingBoneReported == SW_TRUE; }
        void setMissingBoneReported() { _bMissingBoneReported = SW_TRUE; }

    private:
        float32 _previousHeight;
        uint8   _bHasPrevious;
        uint8   _bPlanted;
        uint8   _bMissingBoneReported;
    };

    class AnimationNotifyComponent;
    class CharacterDataReader;
    class GameObject;
    class IAnimationNotifyHandler;
    class XMLNode;

    /** @brief 처리기 인자의 종류입니다. 읽을 때 이 종류로 검사합니다(숫자 필드에 문자열이 있으면 오류입니다). */
    ENUM()
    enum class AnimationNotifyParamType : uint8
    {
        Name = 0, ///< 이름이다(소켓, 이벤트, 레이어). `hashed_string` 으로 보관한다.
        Text,     ///< 글이다(사운드나 프리팹 경로).
        Float,    ///< 실수다.
        Vector,   ///< 세 수 "x y z" 다.
        Bool,     ///< 참과 거짓이다.
        Tags,     ///< 태그 목록이다(구분자는 `XMLReadUtil::kListSeparators`). 선언되지 않은 태그는 읽기 오류다.
        Action,   ///< 등록된 게임 동작 호출 하나다(`GameActionCall`, 예 `flag.set(a, 1)`).
    };

    /**
     * @brief 처리기가 받는 인자 하나의 선언입니다. 선택 인자의 "적지 않음" 값도 여기 한 곳에 둡니다.
     * @details 테이블을 읽을 때 적지 않은 선택 인자는 이 선언의 값으로 채운다 — 그래서 처리기는 인자를 읽을 때 대신할 값을 넘기지 않는다.
     *          이름 · 글 · 벡터 · 태그 · 동작의 "적지 않음" 은 빈 이름 · 빈 글 · 영벡터 · 빈 목록 · 빈 호출이다.
     */
    struct AnimationNotifyParamDesc
    {
        const utf8*              _pName{ nullptr };
        AnimationNotifyParamType _type{ AnimationNotifyParamType::Name };
        bool                     _bRequired{ false };
        bool                     _bAbsentBool{ false }; ///< 적지 않은 선택 참거짓 인자의 값
        float32                  _absentNumber{ 0.0f }; ///< 적지 않은 선택 실수 인자의 값
    };

    /** @brief 테이블 항목 하나입니다. 알림 이름에서 처리기와 인자로 가는 매핑입니다. */
    struct SW_API AnimationNotifyDef
    {
        /** @brief 테이블 항목 하나에 적힌 인자 값 하나입니다(종류에 맞는 필드만 씁니다). */
        struct Param
        {
            hashed_string            _name{};
            hashed_string            _nameValue{};
            string                   _text{};
            float3                   _vector{};
            TagContainer             _tags{};
            GameActionCall           _action{};
            float32                  _number{ 0.0f };
            AnimationNotifyParamType _type{ AnimationNotifyParamType::Name };
            bool                     _bValue{ false };
        };

        hashed_string _notify{};
        hashed_string _handlerName{};
        ConditionExpr _when{}; ///< 거짓이면 처리기를 부르지 않는다(비면 늘 부른다). 구간 알림은 시작에서 한 번 본다
        vector<Param> _listParam{};

        /** @brief 이 항목의 처리기를 등록 목록에서 이름으로 찾습니다. 포인터를 들지 않는다 — 처리기를 올린 모듈을 내리면 nullptr 이고(그 항목은 처리하지 않는다), 바꿔 올리면 새 이미지의 것이다. */
        const IAnimationNotifyHandler* findHandler() const;
        /**
         * @brief 인자 값들입니다. 선언한 인자는 읽을 때 모두 채워지므로(적지 않은 선택 인자는 선언의 값) 늘 있습니다.
         *        처리기가 선언하지 않은 이름을 물으면 단언하고 형식의 0 값입니다(처리기 코드의 결함).
         */
        hashed_string getNameParam( const hashed_string& name ) const;
        string        getTextParam( const hashed_string& name ) const;
        float32       getFloatParam( const hashed_string& name ) const;
        float3        getVectorParam( const hashed_string& name ) const;
        bool          getBoolParam( const hashed_string& name ) const;
        /** @brief 태그 · 동작 인자는 이 항목 안을 가리킵니다(항목보다 오래 쥐지 않습니다). */
        const TagContainer&   getTagsParam( const hashed_string& name ) const;
        const GameActionCall& getActionParam( const hashed_string& name ) const;

    private:
        /** @brief 선언한 인자를 찾습니다. 없으면 단언합니다. */
        const Param* findDeclaredParam( const hashed_string& name ) const;
        /** @brief 이름의 인자입니다. 처리기가 선언하지 않은 이름이면 nullptr 입니다. */
        const Param* findParam( const hashed_string& name ) const;
    };

    /** @brief 알림 테이블 하나입니다. 파일 머리말을 참고하세요. */
    class SW_API AnimationNotifyCatalog
    {
    public:
        /** @brief 알림 테이블 파일의 확장자입니다. */
        static constexpr string_view kExtension = ".notifies.xml";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `AnimationNotifyCatalog.cpp` 의 공유 캐시 줄). 타입 있는 참조 `AssetRef<AnimationNotifyCatalog>` 가 접미사로 가른다. */
        static constexpr AssetTypeDesc kAssetType{ "AnimationNotifyCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        /** @brief XML 텍스트에서 읽습니다(지금 내용을 비우고). 처리기는 등록 목록(`AnimationNotifyHandlerRegistry`)에서 이름으로 찾습니다. 오류가 있으면 모두 로그로 내고 false 입니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName );
        /** @brief 에셋 파일에서 읽습니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );

        /** @brief 알림 이름의 항목을 반환합니다. 없으면 nullptr 입니다(테이블에 없는 알림은 처리하지 않으며, 게임 코드가 목록을 직접 읽을 수 있습니다). */
        const AnimationNotifyDef* findEntry( const hashed_string& notify ) const;
        /** @brief 줄들입니다. */
        const vector<AnimationNotifyDef>& getEntries() const { return _listEntry; }
        /** @brief 발 닿음 감지 줄들입니다(`<FootContact>`). */
        const vector<AnimationFootContactDef>& getFootContacts() const { return _listFootContact; }
        /** @brief 그 알림을 발 닿음 감지가 내는지 반환합니다. 그러면 클립의 같은 이름 알림은 처리하지 않습니다. */
        bool isFootContactNotify( const hashed_string& notify ) const;
        /** @brief 알림이 스폰할 프리팹 경로를 더합니다 — 공유 캐시로 미리 읽을 때 함께 읽어 첫 알림의 프레임이 프리팹을 읽지 않는다(`AssetLoadOperation::collectReferencedAssetPaths`). */
        void collectReferencedAssetPaths( vector<string>& inoutListPath ) const;

    private:
        void readRoot( const XMLNode& root, CharacterDataReader& reader );
        void readEntry( const XMLNode& node, CharacterDataReader& reader );
        void readFootContact( const XMLNode& node, CharacterDataReader& reader );

    private:
        vector<AnimationNotifyDef>      _listEntry;
        vector<AnimationFootContactDef> _listFootContact;
    };

    /**
     * @brief 열린 구간 알림 하나의 상태 슬롯입니다(처리기가 시작에서 채우고 틱마다 읽습니다). 처리기는 상태를 갖지 않으므로 여기에 둡니다.
     * @details 칼 궤적 판정은 지난 칼날 표본점(비었으면 아직 없다)과 이미 맞힌 오브젝트를(`MeleeHit::sweep` 의 상태), 모션 워핑은 창의 끝 시각을 적는다.
     */
    struct AnimationNotifyStateData
    {
        vector<float3>           _listPreviousPoint{};
        vector<GameObjectHandle> _listHitTarget{};
        MeleeSweepScratch        _sweepScratch{}; ///< 틱마다 쓰는 스윕 그릇 — 창이 열려 있는 동안 용량을 잇는다
        float32                  _elapsed{ 0.0f };
        float32                  _endTime{ 0.0f };
    };

    /**
     * @class IAnimationNotifyHandler
     * @brief 알림 처리기 종류 하나입니다. 상태를 갖지 않습니다(구간의 상태는 `AnimationNotifyStateData`). 게임 스레드에서 불립니다(틱 밖).
     * @details 길이 없는 알림은 `onNotify`, 구간 알림은 `onNotifyBegin` → 프레임마다 `onNotifyTick` → `onNotifyEnd` 입니다. 구간을 받지 않는 처리기
     *          (`supportsState` 거짓)에 구간 알림이 오면 시작에서 `onNotify` 한 번입니다. 구간 처리기도 길이 없는 알림은 `onNotify` 로 받습니다
     *          (칼 궤적은 한 순간의 칼날 판정, 이벤트는 순간 이벤트).
     *          처리기를 정의한 .cpp 가 클래스 바로 뒤의 한 줄로 올린다(게임 · 키트도 같다). 엔진 처리기는 `AnimationNotifyCatalog.cpp` 에 있고,
     *          게임플레이 큐 · 게임 동작처럼 게임 층이 아는 것은 `CueNotifyHandler.cpp` · `GameActionNotifyHandler.cpp` 에 있다.
     *          `SW_STATIC_REGISTRATION( PlaySoundHandler, PlaySound, );`
     *          표의 `when` 이 거짓이면 그 알림(구간이면 구간 전체)은 처리기에 오지 않는다.
     */
    class SW_API IAnimationNotifyHandler
    {
    public:
        /** @brief 알림 처리기의 정적 등록자입니다. */
        using AutoRegister = NamedEntryAutoRegister<IAnimationNotifyHandler>;

        static constexpr const utf8* kEntryType = "Animation notify handler";

        /** @brief 처리기 한 번의 호출 문맥입니다. */
        struct Context
        {
            AnimationNotifyComponent&   _component;
            GameObject&                 _owner;
            const AnimationNotifyDef&   _entry;
            const AnimationFiredNotify& _fired;
            AnimationNotifyStateData*   _pState{ nullptr }; ///< 구간 알림이면 그 상태 슬롯이고, 아니면 nullptr 이다.
            float32                     _deltaSeconds{ 0.0f };
        };

        IAnimationNotifyHandler()                                            = default;
        virtual ~IAnimationNotifyHandler()                                   = default;
        IAnimationNotifyHandler( const IAnimationNotifyHandler& )            = delete;
        IAnimationNotifyHandler& operator=( const IAnimationNotifyHandler& ) = delete;

        /** @brief 테이블의 `handler="…"` 에 적는 이름입니다. */
        virtual string_view getEntryName() const = 0;
        /** @brief 받는 인자 선언입니다. 테이블 항목이 이 밖의 인자를 쓰면 읽기 오류입니다. */
        virtual vector_reference<const AnimationNotifyParamDesc> getParams() const = 0;
        /** @brief 구간 알림(시작, 틱, 끝)을 받는지 반환합니다. */
        virtual bool supportsState() const { return false; }
        /**
         * @brief 소켓 · 본 위치로 게임 판정(맞음)을 하는지 반환합니다. 참이면 이 처리기를 쓰는 표를 단 유닛은 화면 밖에서도 본을 갱신해야 한다
         *        (`SkeletalMeshComponent::validateBonesWhenNotRendered`, 아니면 로드 오류). 소리 · 발자국 · 카메라 흔들림처럼 보이는 효과만 내는 처리기는 거짓이다.
         */
        virtual bool needsBonesWhenNotRendered() const { return false; }
        /** @brief 길이 없는 알림이 울렸습니다. */
        virtual void onNotify( Context& /*context*/ ) const {}
        /** @brief 구간이 열렸습니다. */
        virtual void onNotifyBegin( Context& /*context*/ ) const {}
        /** @brief 구간이 열린 채 한 프레임이 지났습니다. */
        virtual void onNotifyTick( Context& /*context*/ ) const {}
        /** @brief 구간이 닫혔을 때 호출합니다(끝 시각을 지났거나, 클립이 빠졌거나, 컴포넌트가 끝났을 때). */
        virtual void onNotifyEnd( Context& /*context*/ ) const {}

        /** @brief 등록 목록입니다. 이름은 대소문자를 보지 않고, 순서는 이름순이다(번역 단위의 초기화 순서와 무관하다). */
        static LockedRegistrationList<const IAnimationNotifyHandler>& getEntries();

    protected:
        /** @brief 처리기가 한 일 하나를 컴포넌트에 적습니다(`AnimationNotifyComponent::Action`). */
        static void record( Context& context, const hashed_string& detail, const float3& position, uint64 targetObjectID, AnimationNotifyPhase phase );
    };

    /** @brief 이름 → 알림 처리기 표입니다. 표를 읽는 작업자의 찾기와 모듈 로더의 등록이 겹치므로 목록이 잠금을 든다. */
    using AnimationNotifyHandlerRegistry = NamedEntryRegistry<IAnimationNotifyHandler>;

    /**
     * @brief 알림 테이블을 읽어 나눠 줍니다("AnimationNotifyCatalog"). 모르는 처리기나 인자는 오류입니다. 다시 읽으면 새 판을 넣습니다(멤버로 쥐는 쪽은 `SharedAssetRef` 로 새 판을 본다).
     * @details 종류의 주인(이 폴더)이 캐시 줄을 든다 — 캐릭터 층에 두면 캐릭터가 알림 디스패치를 include 한다.
     */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_API_EXTERN_TEMPLATE, AnimationNotifyCatalog );
} // namespace sw
