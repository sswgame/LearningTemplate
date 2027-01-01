/**
 * @file ResolvedAppearance.h
 * @brief 외형 해석입니다. 프리셋, 장비 상태, 보이는 장비 덮어쓰기, 꾸미기 값, 태그를 입력으로 받아 실제로 그릴 외형(부품, 숨김 영역, 모프, 머티리얼 값, 소켓)과 그 설명을 만듭니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearancePlacement.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearancePartDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/SkinLayerCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ExpandedAppearance;

    class AppearanceDatabase;

    /** @brief 해석된 부품 하나입니다. 스폰(풀), 부착, 병합하는 쪽이 이 값을 그대로 씁니다. */
    struct ResolvedPart
    {
        AppearancePlacement            _placement{}; ///< 소켓 부착과 스프라이트에 쓰는 배치 정보. 소켓 후보(한 이름 공간), 오프셋, 회전을 담는다
        hashed_string                  _owner{};     ///< 슬롯 또는 꾸미기 매개변수. 비어 있으면 몸
        hashed_string                  _itemID{};    ///< 장비 부품이면 아이템 id
        hashed_string                  _visualID{};
        hashed_string                  _partName{};
        hashed_string                  _variant{};         ///< 고른 메시 변형(비어 있으면 기본)
        hashed_string                  _materialVariant{}; ///< 고른 머티리얼 변형(비어 있으면 기본)
        hashed_string                  _asset{};           ///< 변형과 규칙을 반영한 메시, 프리팹, 스프라이트
        hashed_string                  _material{};        ///< 변형과 규칙을 반영한 머티리얼(비어 있으면 에셋의 것)
        vector<AppearanceSectionDef>   _listSection{};     ///< 스킨드 부품의 구간마다 머티리얼. 부품의 것 위에 변형 · 머티리얼 변형 · 규칙(`SwapMaterial section`)을 반영했다
        hashed_string                  _skeleton{};        ///< 비어 있으면 루트 본 하나짜리 암묵 스켈레톤
        hashed_string                  _socketSet{};
        hashed_string                  _rig{};             ///< 스킨드 부품의 자기 후처리 리그(있으면 몸을 리더로 따르지 않는다)
        hashed_string                  _fit{};             ///< 피팅 데이터(`*.partfit.xml`). 비어 있으면 피팅하지 않는다
        hashed_string                  _fitTables{};       ///< 피팅 표(`*.fit.xml`). 몸 부품만 가진다
        hashed_string                  _bodyShapes{};      ///< 체형 축 데이터(`*.bodyshape.xml`). 몸 부품만 가진다
        hashed_string                  _state{};           ///< 외형 상태
        hashed_string                  _damageStage{};     ///< 피해 단계(비어 있으면 멀쩡함)
        int32                          _layer{ 0 };        ///< 스프라이트 부품의 레이어 안 그리기 순서(`SpriteComponent::setOrderInLayer` — 클수록 위)
        float32                        _lodDetail{ 1.0f }; ///< 병합 메시 LOD 규칙(`AppearancePartDef::_lodDetail`)
        uint32                         _lodDropLevel{ 0 }; ///< 병합 메시 LOD 규칙(`AppearancePartDef::_lodDropLevel`)
        optional<PrimitiveRenderFlags> _renderFlags{};     ///< 그리는 패스 · 렌더 레이어 · 조명 채널. 비어 있으면 메시 · 프리팹이 저작한 값
        AppearancePartType             _type{ AppearancePartType::Skinned };
        uint8                          _bDeforms{ SW_TRUE }; ///< 스킨드 부품이 스키닝으로 휘는지 여부. 아니면 소켓(본 이름 포함) 하나를 따르는 단단한 메시 조각이다

        /** @brief 몸 스켈레톤으로 스키닝하는 부품(휘는 스킨드)이면 true 입니다. 몸 · 리더 포즈 · 피팅 · 병합은 이 부품만 다룬다. */
        bool isSkinnedFollower() const { return _type == AppearancePartType::Skinned && _bDeforms == SW_TRUE; }
        /** @brief 소켓에 붙여 두는 부품이면 true 입니다 — 프리팹, 스프라이트, 휘지 않는 스킨드 조각. 몸 수정은 그려지는 것이 없어 아니다. */
        bool isSocketBound() const { return _type == AppearancePartType::SocketPrefab || _type == AppearancePartType::Sprite || ( _type == AppearancePartType::Skinned && _bDeforms == SW_FALSE ); }
    };

    /** @brief 머티리얼 값이 적용되는 대상입니다. */
    ENUM()
    enum class ResolvedMaterialTarget : uint8
    {
        Parameter = 0, ///< 머티리얼 매개변수(스칼라이면 x 만 쓴다)
        DyeChannel,    ///< 마스크 염색 채널
        PaletteSwap,   ///< 스프라이트 팔레트 슬롯
    };

    /** @brief 머티리얼 매개변수에 쓰는 값의 모양입니다. 값을 만든 쪽이 정하며, 적용은 이 모양 그대로 쓴다(float4 글로 바꿔 스칼라에 쓰지 않는다). */
    ENUM()
    enum class ResolvedMaterialShape : uint8
    {
        Scalar = 0, ///< float 하나(`_value._x`). 머티리얼의 Float · Range 매개변수에 쓴다.
        Vector,     ///< float4. 머티리얼의 Float2 · Float3 · Float4 · Color 매개변수에 쓴다.
    };

    /** @brief 굽기에 넘길 피부 층 하나입니다. 종류의 값(마스크 · 섞기 · 덮어쓰기 · 경계)과 고른 값(전송 정밀도, 견본으로 맞춘 색)을 합친 것입니다. */
    struct ResolvedSkinLayer
    {
        SkinLayerValue _value{};
        float2         _regionMin{};
        float2         _regionMax{ 1.0f, 1.0f };
        hashed_string  _mask{};
        float32        _roughness{ 0.5f };
        float32        _roughnessWeight{ 0.0f };
        float32        _metallic{ 0.0f };
        float32        _metallicWeight{ 0.0f };
        float32        _smearResistance{ 0.0f };
        SkinLayerBlend _blend{ SkinLayerBlend::Normal };
        uint8          _bPlaceable{ SW_FALSE };
    };

    /** @brief 망가져 떨어져 나간 부품입니다. 부착을 해제하고 물리로 넘길 대상(소켓 부착 컴포넌트의 ReleasedPhysics)과 충격 힌트, 망가지는 방식을 담습니다. */
    struct ResolvedDetachedPart
    {
        AppearancePlacement _placement{}; ///< 떨어지기 전의 배치
        float3              _impulse{};
        hashed_string       _owner{};
        hashed_string       _itemID{};
        hashed_string       _partName{};
        hashed_string       _asset{};
        hashed_string       _severRegion{};       ///< 함께 자를 몸 영역(`Sever` 일 때만)
        float32             _breakStrain{ 0.0f }; ///< 조각낼 변형(`Debris` 일 때만 쓴다)
        AppearanceBreakMode _breakMode{ AppearanceBreakMode::Detach };
        uint8               _bFromDamageStage{ SW_FALSE }; ///< 피해 단계 때문에 떨어졌는지 여부(아니면 맞아서 떨어진 것)
    };

    /** @brief 해석 단계입니다. 설명을 단계별로 분류하는 데 씁니다. */
    ENUM()
    enum class AppearanceTraceStep : uint8
    {
        Customization = 0,
        Occupancy,
        SetComplete,
        Damage,
        Rule,
        Output,
    };

    /**
     * @brief 슬롯 하나에 낀 아이템입니다. 부품을 내지 않는 아이템(몸 채널만 바꾸는 굽 신발)도 들고, 숨긴 아이템도 낀 것이다.
     *        해석 결과(`ResolvedAppearance::_listSlotItem`)와 컴포넌트의 슬롯 덮어쓰기(`CharacterAppearanceComponent::setSlotItem`)가 함께 쓴다.
     */
    REFLECT( DevReflect )
    struct AppearanceSlotItem
    {
        REFLECT_BODY( DevReflect );
        hashed_string _slot{};
        hashed_string _itemID{};
    };

    /**
     * @brief 해석 결과입니다. 순서는 결정적이며 몸, 꾸미기 외형, 슬롯 테이블 순서의 장비 순입니다. `_hash` 가 캐시 키입니다.
     * @details `_meshHash` 는 병합 메시에 들어가는 것(스킨드 부품, 몸 수정, 모프, 머티리얼 에셋 · 구간 머티리얼, 숨김 영역)만 본다 — 머티리얼 값(염색)은 인스턴스에 걸려 넣지 않는다. 외형 상태(뽑음, 꽂음)나 부착물만 바뀌면
     *          해시가 그대로이므로 병합 메시를 다시 베이크하지 않아도 된다.
     */
    REFLECT( DevReflect )
    struct SW_GAME_API ResolvedAppearance
    {
        REFLECT_BODY( DevReflect );
        /** @brief 모프 가중치 하나입니다. 주인이 비어 있으면 몸입니다. */
        struct Morph
        {
            hashed_string _owner{};
            hashed_string _name{};
            float32       _weight{ 0.0f };
        };

        /**
         * @brief 머티리얼 값 하나입니다. `_part` 가 비어 있으면 주인의 모든 부품에, `_section` 이 비어 있으면 부품의 모든 구간에 적용합니다.
         * @details 구간은 메시 구간 이름(`AppearanceSectionDef::_name`)이다. 병합한 부품도 원본 구간 이름으로 짚는다 — 합친 구간 이름은 조립이 만든 것이라 데이터가 알 수 없다.
         */
        struct MaterialValue
        {
            float4                 _value{};
            ResolvedMaterialShape  _shape{ ResolvedMaterialShape::Vector };
            ResolvedMaterialTarget _target{ ResolvedMaterialTarget::Parameter };
            hashed_string          _owner{};
            hashed_string          _part{};
            hashed_string          _section{};
            hashed_string          _name{};
            int32                  _channel{ 0 };
        };

        /** @brief 본 비율 보정 값 하나(`BoneProportion` 대상 이름)입니다. */
        struct ResolvedBoneProportion
        {
            hashed_string _owner{};
            hashed_string _name{};
            float32       _value{ 0.0f };
        };

        /** @brief 꾸미기 부착물 하나(조준경, 보석, 데칼)입니다. 소켓은 한 이름 공간 안의 이름입니다(`MainHand.Rail`). */
        struct Attachment
        {
            AppearancePlacement _placement{};
            hashed_string       _owner{};
            hashed_string       _parameter{};
            hashed_string       _option{};
            hashed_string       _asset{};
        };

        /** @brief 소켓 이름 공간의 출처 하나입니다. 이 부품의 소켓 에셋 이름 앞에 `<_owner>.` 를 붙여서 이름 공간에 넣습니다. 주인이 비어 있으면 몸 소켓 이름을 그대로 씁니다. */
        struct SocketSource
        {
            hashed_string _owner{};
            hashed_string _partName{};
            hashed_string _socketSet{};
        };

        /** @brief 보이는 장비 하나가 몸의 움직임에 하는 일입니다(`ItemVisualDef::_motionSet` · `_equipMontage`). 둘 다 비면 목록에 없다. */
        struct EquipmentMotion
        {
            hashed_string _slot{};
            hashed_string _itemID{};
            hashed_string _motionSet{};    ///< 몸의 애니메이션 셋을 덮는 셋. 목록의 뒤가 이긴다
            hashed_string _equipMontage{}; ///< 새로 낀 순간 한 번 재생할 상태
        };

        /** @brief 설명 한 항목입니다. 무엇(규칙 id, 세트 id, 슬롯)이 무엇을 했는지 담으며, 편집 창의 "왜 이렇게 보이나" 에 씁니다. */
        struct TraceEntry
        {
            string              _message{};
            hashed_string       _source{};
            AppearanceTraceStep _step{ AppearanceTraceStep::Output };
        };

        /** @brief 규칙이 숨긴 것 하나입니다(`<Hide target part>` — 부품이 비면 그 주인 전체). 같은 것을 여럿이 숨기면 우선순위가 가장 높은 규칙 하나만 남는다. */
        struct HiddenPart
        {
            hashed_string _owner{};
            hashed_string _part{};
            hashed_string _rule{};
        };

        vector<ResolvedPart>             _listPart{};
        vector<Morph>                    _listMorph{};
        vector<MaterialValue>            _listMaterialValue{};
        vector<ResolvedBoneProportion>   _listBoneProportion{};
        vector<Attachment>               _listAttachment{};
        vector<SocketSource>             _listSocketSource{};
        vector<AppearanceSocketOverride> _listSocketOverride{};
        vector<ResolvedDetachedPart>     _listDetachedPart{};
        vector<ResolvedSkinLayer>        _listSkinLayer{}; ///< 그릴 피부 층(숨긴 층 · 모르는 층은 빠진다) — 굽기 순서
        vector<hashed_string>            _listHiddenRegion{};
        vector<HiddenPart>               _listHiddenByRule{};    ///< 규칙이 숨긴 주인 · 부품과 그 규칙(숨긴 이유 — 감시 값 · 편집 창). 결과 부품 목록에는 숨긴 것이 없다
        vector<AppearanceSlotItem>       _listSlotItem{};        ///< 슬롯 표 순서로 낀 아이템(장비 덮어쓰기 뒤). 부품에서 아이템을 찾으면 부품 없는 아이템이 빈 슬롯으로 보인다
        vector<EquipmentMotion>          _listMotion{};          ///< 슬롯 표 순서로 보이는 장비의 움직임(덮는 셋 · 끼는 몽타주)
        vector<hashed_string>            _listMaterialChannel{}; ///< 나온 부품의 머티리얼이 받은 몸 채널(`<ChannelMaterial>`) — 체형 축 데이터가 모르는 채널이어도 오류가 아니다
        vector<TraceEntry>               _listTrace{};
        hashed_string                    _presetID{};
        hashed_string                    _bodyType{};
        hashed_string                    _bodyShape{};
        hashed_string                    _face{};
        hashed_string                    _bodyProfile{}; ///< 몸 프로필 id(지글 · 주름 · 동공 · 체액 — 외형 컴포넌트가 리그 · 얼굴 · 표면에 건다)
        uint64                           _hash{ 0 };
        uint64                           _meshHash{ 0 };

        const ResolvedPart* findPart( const hashed_string& owner, const hashed_string& partName ) const;
        bool                hasOwner( const hashed_string& owner ) const;
        bool                isRegionHidden( const hashed_string& region ) const;
        const Morph*        findMorph( const hashed_string& owner, const hashed_string& name ) const;
        /** @brief 주인 @p owner 의 부품 @p partName 을 숨긴 규칙 id 입니다(주인 전체를 숨긴 규칙 포함). 규칙이 숨기지 않았으면 빈 이름입니다. */
        hashed_string findHidingRule( const hashed_string& owner, const hashed_string& partName ) const;
        /** @brief @p slot 에 낀 아이템입니다. 빈 슬롯이면 빈 이름입니다. */
        hashed_string findSlotItem( const hashed_string& slot ) const;
        /** @brief @p source 가 남긴 설명 항목 수입니다. 테스트와 편집 창에 씁니다. */
        uint32 countTrace( const hashed_string& source ) const;

        // 순수 함수입니다. 같은 데이터와 같은 입력이면 같은 결과와 같은 해시가 나옵니다. 스레드, 시간, 주소는 결과에 영향을 주지 않습니다.
        // 정해진 순서로 한 번 돈다. 펼친 프리셋(입력), 꾸미기(값 정규화와 조건), 슬롯(형상 변경과 숨김), 슬롯 점유, 세트 완성 표현, 피해 단계,
        static void resolve( const AppearanceDatabase& database, const ExpandedAppearance& spec, ResolvedAppearance& outResolved );
        /** @brief 피해를 전송 정밀도(255 단계)로 맞춥니다. 해석기는 맞춘 값만 씁니다. */
        static float32 snapDamage( float32 damage );

    private:
        /** @brief 결과 전체의 해시입니다(설명은 빼고, 메시 쪽은 미리 계산한 @p meshHash 로 접는다). */
        FUNCTION( TestCallable )
        static uint64 computeHash( const ResolvedAppearance& resolved, uint64 meshHash );
        /** @brief 병합 메시에 들어가는 것만으로 계산한 해시입니다. */
        FUNCTION( TestCallable )
        static uint64 computeMeshHash( const ResolvedAppearance& resolved );
    };
} // namespace sw
