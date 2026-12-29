/**
 * @file RigSaveParams.h
 * @brief 리그 파일(`*.rig.xml`)의 노드 무게 · 켬 · 대상 오프셋을 바꾸고 노드를 더하고 빼고 노드 칸을 고쳐 되쓰는 편집기 도구입니다
 *        (리그 디버그 창의 "Save to rig" · 노드 저작, 대상 오프셋 기즈모 RigTargetGizmoVisualizer 가 함께 쓴다 — 그래서 커맨드 층에 있다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class PoseModifierComponent;
    class RigAsset;
    class RigInstance;
    class RigNodeRegistrySubsystem;
    class Skeleton;
} // namespace sw

namespace sw::editor
{
    /** @brief 노드 속성이 가리키는 것입니다 — 편집 칸을 글로 칠지 본 · 대상 목록에서 고를지 정한다(`RigSaveParams::collectNodeAttributes`). */
    ENUM()
    enum class RigNodeAttributeType : uint8
    {
        Text = 0, ///< 수 · 벡터 · 깃발 같은 값(글로 고친다)
        Bone,     ///< 스켈레톤의 본 이름
        Target,   ///< 이 리그의 대상 이름
    };

    /** @brief 리그 파일 되쓰기 한 번의 값입니다. 빈 목록은 그 종류를 건드리지 않습니다. */
    REFLECT( DevReflect )
    struct RigSaveParams
    {
        REFLECT_BODY( DevReflect );
        /** @brief 에디터가 리그 파일에 되써 넣는 노드 하나의 값입니다(`RigSaveParams::rewriteRigXML`). 노드는 이름으로 찾습니다(이름은 파일 안에서 하나다). */
        struct NodeSaveParams
        {
            hashed_string _name{};
            float32       _weight{ 1.0f };
            bool          _bEnabled{ SW_TRUE };
        };

        /** @brief 에디터가 리그 파일에 되써 넣는 대상 하나의 오프셋입니다(`translation` · `rotation`, 대상의 본 · 소켓 공간). 대상은 이름으로 찾습니다. 스케일은 쓰지 않습니다. */
        struct TargetSaveParams
        {
            hashed_string _name{};
            float3        _translation{};
            quaternion    _rotation{};
        };

        /** @brief 노드의 속성 하나를 바꾸는 값입니다(대상 본 고르기 · 종류마다의 칸). 노드는 이름으로 찾습니다. */
        struct NodeAttributeSaveParams
        {
            hashed_string _name{};
            string        _key{};
            string        _value{};
        };

        /** @brief 새 노드 원소 하나를 지을 값입니다(`RigSaveParams::makeNodeXML`). */
        struct NodeTemplateParams
        {
            hashed_string         _type{};
            hashed_string         _name{};
            hashed_string         _target{};   ///< 종류가 대상을 받을 때 그 이름. 비었는데 종류가 대상을 요구하면 만들지 못한다
            vector<hashed_string> _listBone{}; ///< 고른 본부터 조상 차례(0 = 고른 본, 1 = 부모 …). 틀이 쓰는 깊이보다 짧으면 만들지 못한다
        };

        /** @brief 리그 파일에 적힌 노드 속성 하나입니다(값만). */
        struct NodeAttribute
        {
            string               _key{};
            string               _value{};
            RigNodeAttributeType _type{ RigNodeAttributeType::Text };
        };

        vector<NodeSaveParams>          _listNode{};
        vector<TargetSaveParams>        _listTarget{};
        vector<hashed_string>           _listRemovedNode{};   ///< 뺄 노드 이름
        vector<NodeAttributeSaveParams> _listNodeAttribute{}; ///< 노드 속성 하나씩(`weight` · `enabled` 는 `_listNode` 가 맡는다)
        vector<string>                  _listAddedNode{};     ///< `<nodes>` 끝에 더할 노드 원소 글(`makeNodeXML`). 노드 순서가 평가 순서라 새 노드는 맨 뒤에 돈다

        /**
         * @brief 종류 @p params._type 의 새 노드 원소 글(`<item type name …>`)을 @p registry 에 등록된 그 종류의 틀(`RigNodeRegistrySubsystem::Type::_newNodeXML`)로 만듭니다(`_listAddedNode` 에 넣는다).
         * @details 틀은 종류마다 필수 칸을 고른 본과 그 조상 · 고른 대상으로 채운다(2 본 IK 는 고른 본이 끝, 부모가 가운데, 조부모가 뿌리). 선택 칸은 적지 않는다(기본값).
         *          틀 없이 등록한 종류(`NotFound`), 조상이 모자란 본 · 대상이 필요한데 없는 경우(`InvalidArgument`)는 실패다.
         */
        [[nodiscard]] static expected<string> makeNodeXML( const RigNodeRegistrySubsystem& registry, const NodeTemplateParams& params );
        /** @brief 종류 @p type 에 새 노드 틀이 있으면 true 입니다(리그 창의 "더할 종류" 목록이 틀 없는 종류를 뺀다). */
        [[nodiscard]] static bool hasNodeTemplate( const RigNodeRegistrySubsystem& registry, const hashed_string& type );
        /** @brief @p modifier 의 리그 파일을 읽어 `collectNodeAttributes` 를 부릅니다. 파일을 읽지 못하면 빈 목록입니다. */
        static void readNodeAttributes( const PoseModifierComponent& modifier, const hashed_string& nodeName, vector<NodeAttribute>& outListAttribute );
        /**
         * @brief 리그 @p asset 을 @p skeleton 에 묶은 편집용 인스턴스를 @p outInstance 에 만듭니다(`RigInstance::initialize`). 못 묶으면 false 이고 인스턴스는 빈 채입니다.
         * @details 컴포넌트의 인스턴스는 플레이 시작에 묶인다 — 플레이 밖에서 리그 창이 노드 줄을 보이고, 되쓰기가 쓰기 전에 묶이는지 볼 때 쓴다.
         *          소켓 대상은 다른 유닛의 것처럼 넘긴다(소켓 표 없이 노드의 본 · 대상 이름만 본다 — 소켓은 리그 창이 고치지 않는다).
         *          못 묶는 노드는 노드가 까닭을 로그로 남긴다(`Rig.RigUnknownBone` 등).
         */
        [[nodiscard]] static bool bindEditInstance( RigInstance& outInstance, const shared_ptr<const RigAsset>& asset, const Skeleton& skeleton, string_view sourceLabel );
        /** @brief 리그 인스턴스 @p instance 의 모든 노드 가중치 · 켜짐을 되쓰기 값으로 만듭니다("Save to rig"). */
        static RigSaveParams makeFromNodes( const RigInstance& instance );
        /**
         * @brief @p modifier 의 리그 파일에 @p params 를 되써 넣고 상태 줄 글을 돌려줍니다(성공하면 `kSavedStatus`). 다른 키는 그대로 둡니다(`rewriteRigXML`).
         * @details 파일 감시가 쓴 파일을 다시 읽으면 같은 리그를 쓰는 모든 인스턴스가 새 값으로 다시 바인딩된다. 파일 글 전후를 @p undoLabel 의
         *          되돌리기 한 단계로 기록하고, 그 단계는 플레이 중에 남겨도 Stop 뒤에 되돌릴 수 있다(`EditorTransaction::pushAssetText`). 글이 그대로면 쓰지도 기록하지도 않는다. 노드를 더하거나 노드 칸을 고친 되쓰기는
         *          @p modifier 의 유닛 스켈레톤에 묶이는지 먼저 보고(`canBindNodes`), 못 묶으면 쓰지 않는다. 노드 저작(더하기 · 빼기 · 칸 고치기)은
         *          씬 편집이 잠긴 동안(플레이 · 베이크) 거절한다 — 다시 읽은 리그가 실행 중인 인스턴스를 새로 묶어 저장하지 않은 가중치 · 켜짐이 사라진다.
         */
        static string writeToRigFile( const PoseModifierComponent& modifier, const RigSaveParams& params, string_view undoLabel );

        /** @brief `writeToRigFile` 이 성공했을 때의 상태 줄 글입니다. */
        static constexpr const utf8* kSavedStatus = "Saved";

    private:
        /**
         * @brief 리그 파일 글(@p xmlText)에서 노드를 빼고 · 노드 속성을 고치고 · 노드를 더하고, 노드 `weight` · `enabled` 와 대상 `translation` · `rotation` 을
         *        @p params 의 값으로 바꾼 글을 @p outXMLText 에 씁니다(리그 디버그 창의 "Save to rig" · 노드 저작과 대상 오프셋 기즈모).
         * @details 다른 속성 · 요소 · 주석은 그대로 둔다 — 쓰는 쪽이 노드 · 대상 종류를 몰라도 된다. `enabled` 는 끈 노드이거나 파일에 이미 있을 때만, `translation` · `rotation` 은
         *          0 · 단위가 아니거나 파일에 이미 있을 때만 쓴다(적지 않음 = 기본). `rotation` 은 도 단위 [피치, 요, 롤]이다(읽기와 같은 배치).
         *          변형(`_base`) 파일에서 물려받은 노드를 빼면 `_op="Remove"` 줄을 적는다(같은 이름을 다시 더하면 그 줄 뒤에 온다). 노드 종류는 바꾸지 않는다 — 종류마다 칸이 달라 빼고 새로 더한다
         *          (유니티 Animation Rigging 의 제약 컴포넌트 · 언리얼 Control Rig 노드도 종류를 바꾸지 못한다).
         *          이름의 노드 · 대상이 없거나 결과가 리그 규칙에 맞지 않으면(다시 읽어 본다) 오류를 남기고 false 이며 @p outXMLText 는 그대로다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool rewriteRigXML( string_view xmlText, string_view sourceLabel, const RigSaveParams& params, string& outXMLText );
        /**
         * @brief 리그 파일 글 @p xmlText 에 적힌 노드 @p nodeName 의 속성을 @p outListAttribute 에 모읍니다(비우고 채운다). 이름 · 종류 · 가중치 · 켜짐은 뺀다.
         * @details 본 · 대상을 가리키는 칸인지는 그 종류의 틀이 정한다(틀에 없는 칸은 글). 변형(`_base`) 파일이 물려받기만 한 노드는 파일에 줄이 없어 빈 목록이다.
         */
        FUNCTION( TestCallable )
        static void collectNodeAttributes( const RigNodeRegistrySubsystem& registry, string_view xmlText, string_view sourceLabel, const hashed_string& nodeName, vector<NodeAttribute>& outListAttribute );
        /** @brief 리그 글 @p xmlText 의 노드가 모두 @p skeleton 에 묶이는지 봅니다(쓰기 전에 — 못 묶는 리그를 쓰면 다시 읽은 뒤 리그가 선다, `bindEditInstance`). */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool canBindNodes( string_view xmlText, string_view sourceLabel, const Skeleton& skeleton );
    };
} // namespace sw::editor
