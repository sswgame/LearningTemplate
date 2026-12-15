/**
 * @file InteractionCatalog.h
 * @brief 상호작용 정의(데이터)입니다. 종류마다 안내 문구 키, 입력 방식(누름, 누르고 있기, 연타, 반응), 단계, 거리, 시야각, 시야, 쿨다운, 태그 조건,
 *        맞춤 지점(모션 워핑 마커), 강조, 권한을 정의하고, 스마트 오브젝트의 슬롯 목록도 담습니다.
 * @details XML 형식은 다음과 같다(`Content/common/data/interactions/default.interactions.xml`).
 * @code
 *     <Interactions>
 *       <Interaction id="Open" prompt="ui.interact.open" mode="Press" maxDistance="2" maxAngle="69.99825" lineOfSight="true" cooldown="0.5"
 *                    requiredTags="" forbiddenTags="State.Stunned" alignment="Front" highlight="Outline" authority="Server"/>
 *       <Interaction id="Revive" prompt="ui.interact.revive" mode="Hold" duration="3" maxParticipants="2"/>
 *       <Interaction id="Craft" maxDistance="1.5">
 *         <Step prompt="ui.craft.gather" mode="Hold" duration="1"/>
 *         <Step prompt="ui.craft.hammer" mode="Mash" presses="6" decay="0.5"/>
 *       </Interaction>
 *       <Interaction id="Takedown" mode="Press" pairedAnimation="anim/takedown_front.pairedanim.xml;anim/takedown_back.pairedanim.xml"
 *                    interactorRole="Attacker" interactableRole="Victim"/>
 *       <SmartObject id="Bench"><Slot id="Left" offset="-0.5 0 0" yaw="180.00041" tags="Activity.Sit"/></SmartObject>
 *     </Interactions>
 * @endcode
 *          단계가 없으면 `<Interaction>` 의 mode, prompt, duration, presses, decay, delayMin, delayMax, window 가 한 단계가 된다. 각도는 라디안으로 적는다(`maxAngle` 은 [0, π], `yaw` 는 [−2π, 2π]). 깨진 숫자와 범위 밖 값은 오류다(자르지 않는다).
 *          `pairedAnimation` 은 단계가 시작될 때 고를 페어드 애니메이션 세트(`;` 로 나눈 경로, 자리에 맞는 첫 세트)이고, 적으면 두 역할 이름이 필수이며
 *          `montage` 와 함께 쓰지 않는다(둘 다 하는 쪽의 애니메이터를 재생한다).
 *          알 수 없는 속성, 원소, 열거자 이름은 경고를 남기고 읽기에 실패한다(`ResourceDataSchemaTest`).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Color.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Object/Component/TagContainer.h"
#include "Engine/Presentation/InstanceHighlight.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;
    template <typename TDef>
    struct PropertyReadResult;

    /** @brief 단계 하나를 끝내는 입력 방식입니다. */
    ENUM()
    enum class InteractionInputMode : uint8
    {
        Press = 0, ///< 한 번 누르면 끝
        Hold,      ///< 누르고 있는 동안 차오른다. 떼면 처음부터 다시 시작한다(`InteractionProgress`)
        Mash,      ///< 누를 때마다 차오르고, 쉬면 줄어든다
        Reaction   ///< 정해지지 않은 때(`_delayMin` ~ `_delayMax`)를 기다렸다가 열린 동안(`_window`) 누른다 — 먼저 누르거나 놓치면 취소(낚시의 입질, 제때 누르기)
    };
} // namespace sw

namespace sw
{
    /** @brief 단계 하나입니다. */
    REFLECT()
    struct SW_GAME_API InteractionStepDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _prompt{}; ///< 안내 문구 키(지역화 테이블의 키)
        PROPERTY()
        hashed_string _montage{}; ///< 이 단계가 시작될 때 하는 쪽의 애니메이터(`SkeletalAnimatorComponent`)가 한 번 재생하는 상태 · 클립 이름. 비면 재생하지 않는다
        PROPERTY( HandRead, Name = "pairedAnimation" )
        vector<string> _listPairedAnimationPath{}; ///< 이 단계가 시작될 때 배치에 맞는 첫 세트로 시작할 페어드 애니메이션(`*.pairedanim.xml`). 비면 시작하지 않는다. `;` 목록이라 카탈로그가 손으로 푼다
        PROPERTY()
        hashed_string _interactorRole{}; ///< 페어드 애니메이션에서 하는 쪽의 애니메이터가 맡는 역할
        PROPERTY()
        hashed_string _interactableRole{}; ///< 페어드 애니메이션에서 대상 오브젝트의 애니메이터가 맡는 역할
        PROPERTY( Min = 0.001, Units = s )
        Duration _duration{ Duration::fromSeconds( 1 ) }; ///< Hold 에서 쓴다. 혼자 차오르는 데 걸리는 초
        PROPERTY( Min = 0.0 )
        float32 _decay{ 0.5f }; ///< Mash 에서 쓴다. 쉬는 동안 초당 줄어드는 진행량(0..1)
        PROPERTY( Min = 1 )
        int32 _presses{ 5 }; ///< Mash 에서 쓴다. 끝내는 데 필요한 누름 횟수
        PROPERTY( Min = 1 )
        int32 _maxParticipants{ 1 };
        PROPERTY( Min = 0.0, Units = s )
        Duration _delayMin{ Duration::fromSeconds( 1 ) }; ///< Reaction 에서 쓴다. 열릴 때까지의 가장 짧은 시간
        PROPERTY( Min = 0.0, Units = s )
        Duration _delayMax{ Duration::fromSeconds( 3 ) }; ///< Reaction 에서 쓴다. 열릴 때까지의 가장 긴 시간
        PROPERTY( Min = 0.001, Units = s )
        Duration _window{ Duration::fromMilliseconds( 500 ) }; ///< Reaction 에서 쓴다. 열려 있는 시간
        PROPERTY()
        InteractionInputMode _mode{ InteractionInputMode::Press };
    };
} // namespace sw

namespace sw
{
    /** @brief 상호작용 종류 하나입니다. */
    REFLECT()
    struct SW_GAME_API InteractionDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string              _id{};
        vector<InteractionStepDef> _listStep;
        // 태그 목록은 계층 이름 검사와 함께 카탈로그가 손으로 읽는다(`readTags`).
        PROPERTY( HandRead )
        TagContainer _requiredTags{}; ///< 하는 쪽이 모두 가져야 하는 태그(열쇠, 능력)
        PROPERTY( HandRead )
        TagContainer _forbiddenTags{}; ///< 하는 쪽이 하나라도 가지면 안 되는 태그(기절)
        PROPERTY( Name = "alignment" )
        hashed_string _alignmentMarker{}; ///< 하는 쪽이 맞춰 설 마커 이름. 모션 워핑에 쓰며 소켓과 마커 에셋의 이름이다
        PROPERTY( Min = 0.0, Units = m )
        float32 _maxDistance{ 2.0f };
        PROPERTY( Min = 0.0, Max = 180.0 )
        Radians _maxAngle{}; ///< 시선과 대상 사이의 허용 각(데이터는 도). 0 이면 검사하지 않는다
        PROPERTY( Min = 0.0, Units = s )
        Duration _cooldown{};
        PROPERTY()
        InstanceHighlightStyle _highlight{ InstanceHighlightStyle::Outline };
        PROPERTY()
        SRGBColor _highlightColor{ 1.0f, 0.9309f, 0.5838f }; ///< 강조 외곽선 색. XML `highlightColor="r,g,b,a"`(알파는 쓰지 않는다)
        PROPERTY()
        GameplayAuthority _authority{ GameplayAuthority::Local };
        PROPERTY( Name = "startEffect", Tooltip = "Ability effect applied to the interactor when the interaction starts (ends with it unless endStartEffect is false)" )
        hashed_string _startEffect{}; ///< 시작에 하는 쪽에 거는 이펙트(채널링 중 이동 금지 · 무적). 건 길 `interaction:<id>`
        PROPERTY( Name = "completeEffect", Tooltip = "Ability effect applied to the interactor when the interaction completes" )
        hashed_string _completeEffect{}; ///< 완료에 거는 이펙트(버프 · 치유). 건 길 `interaction:<id>:complete`
        PROPERTY( Name = "cancelEffect", Tooltip = "Ability effect applied to the interactor when the interaction is cancelled" )
        hashed_string _cancelEffect{}; ///< 취소에 거는 이펙트(실패 벌). 건 길 `interaction:<id>:cancel`
        PROPERTY()
        uint8 _bLineOfSight : 1;
        PROPERTY( Name = "endStartEffect", Tooltip = "Remove the start effect when the interaction completes or is cancelled" )
        uint8 _bEndStartEffect : 1; ///< 끝(완료 · 취소)에 시작 효과를 지운다 — 지속형 상태 효과의 종료 규칙

        InteractionDef();

        /** @brief 하는 쪽의 태그가 조건을 만족하면 true 입니다. */
        bool allowsInteractor( const TagContainer& interactorTags ) const;
    };
} // namespace sw

namespace sw
{
    /** @brief 스마트 오브젝트의 슬롯 하나입니다(벤치 좌석, 엄폐 지점, 작업대 앞). */
    REFLECT()
    struct SW_GAME_API SmartObjectSlotDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( HandRead )
        TagContainer _tags{}; ///< 슬롯이 하는 일(Activity.Sit, Cover.Low). 카탈로그가 손으로 읽는다(`readTags`)
        PROPERTY( Units = m )
        float3 _offset{}; ///< 오브젝트 로컬 위치
        PROPERTY( Min = -360.0, Max = 360.0 )
        Radians _yaw{}; ///< 오브젝트 로컬 방향(데이터는 도)
    };
} // namespace sw

namespace sw
{
    /** @brief 스마트 오브젝트 하나입니다. 슬롯 목록을 담으며, 플레이어와 AI 가 같은 정의로 슬롯을 차지합니다. */
    REFLECT()
    struct SW_GAME_API SmartObjectDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string              _id{};
        vector<SmartObjectSlotDef> _listSlot{};
    };
} // namespace sw

namespace sw
{
    /**
     * @class InteractionCatalog
     * @brief `<Interactions>` 의 상호작용과 스마트 오브젝트 정의입니다. `acquire` 는 경로마다 한 번 읽어서 공유하므로, 컴포넌트들이 같은 테이블을 봅니다.
     */
    class SW_GAME_API InteractionCatalog : public XMLCatalog<InteractionCatalog>
    {
        friend class XMLCatalog<InteractionCatalog>;

    public:
        /** @brief 이 데이터 종류입니다(등록은 `InteractionCatalog.cpp` 의 줄이 로더를 더한다). 접미사가 없어 타입 있는 참조 `AssetRef<InteractionCatalog>` 는 경로 규칙으로 가른다. */
        static constexpr AssetTypeDef kAssetType = AssetTypeDef::makeDataFile( "interactions", AssetPathRule{ {}, {}, ".interactions.xml" }, {} );

        [[nodiscard]] expected<int32> addInteraction( const InteractionDef& def ) { return _interactionCatalog.tryAdd( def ); }
        [[nodiscard]] expected<int32> addSmartObject( const SmartObjectDef& def ) { return _smartObjectCatalog.tryAdd( def ); }

        const InteractionDef*         findInteraction( const hashed_string& id ) const { return _interactionCatalog.find( id ); }
        const SmartObjectDef*         findSmartObject( const hashed_string& id ) const { return _smartObjectCatalog.find( id ); }
        const vector<InteractionDef>& getInteractions() const { return _interactionCatalog.getAll(); }
        const vector<SmartObjectDef>& getSmartObjects() const { return _smartObjectCatalog.getAll(); }

    private:
        static constexpr const utf8* kXMLRootName = "Interactions"; ///< 루트 원소(`XMLCatalog`)

        [[nodiscard]] bool                               loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool                               loadInteraction( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool                               loadSmartObject( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] PropertyReadResult<InteractionDef> readInteraction( const XMLNode& node, ValidationContext& context ) const;
        [[nodiscard]] PropertyReadResult<SmartObjectDef> readSmartObject( const XMLNode& node, ValidationContext& context ) const;

    private:
        GameCatalog<InteractionDef> _interactionCatalog{};
        GameCatalog<SmartObjectDef> _smartObjectCatalog{};
    };

    /** @brief 공유 캐시("interactions")는 GameFramework 가 인스턴스화합니다(`InteractionCatalog.cpp`). 다시 읽으면 떼어 낸다 — 정의를 쥔 컴포넌트 · 세션은 옛 테이블을 끝까지 쥔다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, InteractionCatalog );
} // namespace sw
