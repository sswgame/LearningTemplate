/**
 * @file RigAsset.h
 * @brief 후처리 리그 에셋(`*.rig.xml`)입니다. 대상 목록과 순서 있는 노드 목록, 그리고 노드 종류 레지스트리(이름에서 생성 함수로)를 담습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Animation/Rig/RigNode.h"
#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AssetComposeContext;

    /** @brief 노드 하나를 만드는 함수입니다. */
    using RigNodeFactory = unique_ptr<RigNode> ( * )();

    /**
     * @class RigNodeRegistrySubsystem
     * @brief 노드 종류 이름에서 생성 함수로 가는 레지스트리입니다. 데이터의 `"type"` 이 여기서 고르고, 모르는 이름은 로드 오류입니다.
     * @details 엔진 서비스 범위가 소유한다. 엔진 노드(IK, 제약, 스프링, 포즈 구동, 발 디딤)는 만들 때 등록되고, 하나라도 거절되면 초기화가 실패한다. 게임과 키트는 `registerNodes` 로 추가한다.
     */
    class SW_API RigNodeRegistrySubsystem final : public Subsystem
    {
    public:
        /** @brief 노드 종류 표의 한 줄입니다. 등록은 표째로 한다(`RigNodeRegistrySubsystem::registerNodes`). */
        struct Type
        {
            /** @brief 표의 생성 함수입니다(`&Type::create<RigJiggleNode>`). @p kArgs 는 생성자에 넘긴다 — 한 노드 형식이 종류 여럿을 맡을 때(`create<RigChainIKNode, true>`). */
            template <typename TNode, auto... kArgs>
            static unique_ptr<RigNode> create()
            {
                return make_unique<TNode>( kArgs... );
            }

            string_view    _name;
            RigNodeFactory _factory;
            /**
             * @brief 새 노드의 첫 데이터(틀)입니다. 종류가 요구하는 칸만 적은 `<item>` 원소이고, 비면 리그 창이 이 종류를 더하지 못한다.
             * @details 자리 표시는 `{bone}`(고른 본) · `{bone1}`(부모) · `{bone2}`(조부모) · `{bone3}` · `{target}` 이다. 사슬은 뿌리부터 적는다(노드가 조상 차례를 본다).
             *          필수 칸을 아는 곳은 노드의 `parse` 라 종류와 함께 등록한다(포즈 노드 종류의 `AnimationPoseNodeType::_fillDefault` 와 같은 자리). 어긋나면 `RigFileRewriteTest.EveryNodeTypeTemplateLoads` 가 진다.
             */
            string_view _newNodeXML{};
        };

        SW_SUBSYSTEM_NAME( "RigNodeRegistrySubsystem", MemoryTag::Animation );

        /** @brief 엔진 노드가 든 표를 만듭니다. */
        RigNodeRegistrySubsystem();

        SubsystemInitResult initializeSubsystem() override { return _bEngineNodesRegistered == SW_TRUE ? SubsystemInitResult::Succeeded : SubsystemInitResult::Failed; }

        /**
         * @brief 표의 종류를 모두 등록합니다. 이름이 비었거나 같은 이름이 이미 있는 줄은 알리고(`Registration.*`) 건너뛴다(먼저 것을 둔다). 거절된 줄이 있으면 false 입니다.
         * @details 줄마다 `&&` 로 이으면 한 줄이 거절될 때 뒤 종류가 등록되지 않아, 데이터가 그 종류를 쓰는 날에야 "모르는 종류" 가 난다. 그래서 표째로 받는다.
         */
        [[nodiscard]] bool registerNodes( span<const Type> listType );
        /** @brief 이름의 노드를 만듭니다. 모르는 이름이면 nullptr 입니다. */
        unique_ptr<RigNode> createNode( const hashed_string& typeName ) const;
        /** @brief 이름의 종류입니다. 모르는 이름이면 nullptr 입니다. */
        const Type* findType( const hashed_string& typeName ) const;
        /** @brief 등록된 종류 이름들을 등록 순서로 반환합니다(진단과 에디터용). */
        vector<hashed_string> getTypeNames() const;

    private:
        RegistrationList<Type> _registry;               ///< 종류 이름 → 종류(등록 순서, 목록이 소유)
        uint8                  _bEngineNodesRegistered; ///< 엔진 노드가 모두 등록됐는가(생성자가 정하고 `initializeSubsystem` 이 본다)

        SW_SUBSYSTEM_SLOT( RigNodeRegistrySubsystem, Required, GameVisible );
    };

    /**
     * @class RigAsset
     * @brief 리그 하나입니다. 대상과 노드(원형)를 담습니다. 노드 순서가 결과를 바꾸므로 파일 순서 그대로 평가합니다.
     * @details 형식은 XML 이며, 모르는 속성 · 자식, 종류, 겹친 이름은 오류다. 값은 속성이고, 벡터는 `x,y,z`, 이름 목록과 객체 목록은 칸 이름의 요소 안에 `<item>` 으로 늘어놓는다.
     *          @code
     *          <RigAsset planar="false">
     *            <targets>
     *              <item name="Grip" socket="Grip" skeletalMesh="Weapon" space="handslot.r" />
     *              <item name="Look" object="LookTarget" />
     *              <item name="Chest" bone="chest" skeletalMesh="Body" translation="0,0,0" rotation="0,0,0" />
     *            </targets>
     *            <nodes>
     *              <item type="TwoBoneIK" name="LeftHand" weight="1" weight_curve="HandIK" weight_slot="Grip"
     *                    root="upperarm.l" mid="lowerarm.l" end="hand.l" target="Grip" match_rotation="true" />
     *            </nodes>
     *          </RigAsset>
     *          @endcode
     *          루트에 `_base="<리그>"` 를 적으면 차이만 적는다(`DataInheritance`, 대상 · 노드의 `name` 이 열쇠). 같은 노드 줄에 다른 뼈 이름을 얹는 체형 변형이 파일 하나로 끝난다.
     *          대상은 `bone`, `socket`, `object` 중 하나를 쓰고, `rotation` 은 도 단위 [피치, 요, 롤] 이다. 노드 종류별 키는 `README.md` 의 테이블에 있다.
     */
    REFLECT( DevReflect )
    class SW_API RigAsset
    {
        friend struct AssetTypeLoader;

    public:
        REFLECT_BODY( DevReflect );
        /** @brief 리그 에셋 확장자입니다. */
        static constexpr string_view kExtension = ".rig.xml";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `RigAsset.cpp` 의 `SW_ASSET_TYPE`). */
        static constexpr AssetTypeDesc kAssetType{ "RigAsset", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        RigAsset();
        ~RigAsset();
        RigAsset( const RigAsset& )            = delete;
        RigAsset& operator=( const RigAsset& ) = delete;
        RigAsset( RigAsset&& ) noexcept;
        /** @brief 이동 대입입니다. 공유 캐시는 쥔 객체를 바꾸지 않는다 — 쓰는 쪽은 다시 받은 객체의 내용 번호로 다시 바인딩합니다. */
        RigAsset& operator=( RigAsset&& ) noexcept;

        /** @brief XML 본문을 읽습니다. 틀리면 false 이고 내용은 부르기 전 그대로입니다(`StagedRead::into`). */
        [[nodiscard]] bool loadFromDetachedText( string_view xml, string_view sourceLabel );

        const vector<RigTargetDef>&        getTargets() const { return _listTarget; }
        const vector<unique_ptr<RigNode>>& getNodes() const { return _listNode; }
        /** @brief 내용 토큰입니다(`IdentityToken`). 읽을 때마다 새 토큰을 받습니다(핫 리로드 감지 — 쓰는 쪽이 토큰을 들고 비교한다). 읽지 않았으면 빈 토큰입니다. */
        const IdentityToken& getContentID() const { return _contentID; }
        /** @brief 2D(평면) 리그인지입니다. */
        bool isPlanar() const { return _bPlanar == SW_TRUE; }

    private:
        /** @brief 합성 문맥을 받는 읽기의 본문입니다. `loadFromAsset` 은 에셋 id 를 실은 문맥(`withAsset`)을, 글 입구는 id 없는 문맥을 넘깁니다(덮어쓰기 층 · 다시 읽기 기록 · 접속 대조는 id 로 읽을 때만 받는다). */
        [[nodiscard]] bool loadComposed( string_view xml, string_view sourceLabel, const AssetComposeContext& context );
        /** @brief 에셋 경로의 파일을 읽습니다. 종류의 로더(공유 캐시)만 부른다 — 쓰는 쪽은 `SharedAssetCache<RigAsset>::load` 로 한 벌을 쥔다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        [[nodiscard]] bool parseRoot( const XMLNode& root, ValidationContext& issues );
        [[nodiscard]] bool loadTargets( const XMLNode& list, ValidationContext& issues );
        [[nodiscard]] bool loadNodes( const XMLNode& list, ValidationContext& issues );
        /** @brief 읽은 대상 줄을 실행 형식으로 옮겨 더합니다. 따르는 곳이 하나가 아니거나 이름이 겹치면 오류이고 false 입니다. */
        [[nodiscard]] bool addTarget( const RigTargetParams& params, ValidationContext& issues );
        /** @brief 노드 줄 하나를 읽습니다. `type` 이 노드를 만들고, 나머지 칸은 그 노드의 구조체가 읽는다. */
        [[nodiscard]] bool loadNode( const XMLNode& value, ValidationContext& issues );
        /** @brief 이름의 대상 번호입니다. 없으면 없음입니다. */
        FUNCTION( TestCallable )
        optional<uint32> findTargetIndex( const hashed_string& name ) const;

    private:
        vector<RigTargetDef>        _listTarget;
        vector<unique_ptr<RigNode>> _listNode;
        IdentityToken               _contentID;
        uint8                       _bPlanar;
    };

    /**
     * @brief 후처리 리그를 나눠 줍니다("RigAsset"). 다시 읽으면 내용 번호(`RigAsset::getContentID`)가 바뀌므로, 쓰는 `PoseModifierComponent` 가 다음 프레임에
     *        다시 바인딩합니다.
     */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_API_EXTERN_TEMPLATE, RigAsset );
} // namespace sw
