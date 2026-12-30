/**
 * @file RigAsset.h
 * @brief 후처리 리그 에셋(`*.rig.xml`)입니다. 대상 목록과 순서 있는 노드 목록을 담습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Animation/Rig/RigNode.h"
#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AssetComposeContext;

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
        static constexpr AssetTypeDesc kAssetType{ "RigAsset", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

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
