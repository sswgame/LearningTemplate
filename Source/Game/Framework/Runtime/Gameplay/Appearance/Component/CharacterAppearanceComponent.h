/**
 * @file CharacterAppearanceComponent.h
 * @brief 외형 컴포넌트입니다. 외형 프리셋(`CharacterAppearance`)을 펼쳐 해석하고, 그 결과를 오브젝트로 조립합니다. 몸 메시, 장비 부품, 소켓 부착, 염색을 처리합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Animation/Scene/AnimationPhaseTask.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetLoadOperation.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/View/PrimitiveRenderFlags.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/BodyShapeSet.h"
#include "Engine/World/Character/Fit/CharacterSurfaceState.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"
#include "Engine/World/Object/GameObject/ComponentHandle.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelection.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSocketRig.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterAppearanceState.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterSurfaceBinding.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/SkinLayerBakeBinding.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ResolvedAppearance;
    struct ResolvedPart;

    enum class CustomizationValueType : uint8; // Game/Framework/Runtime/Gameplay/Appearance/Catalog/CustomizationSchemaDef.h

    struct CharacterAppearanceDef;
    struct CharacterAppearanceMeshBuild;
    struct ExpandedAppearance;
    struct FitResult;

    class AppearanceDatabase;
    class AppearanceJobSystem;
    class AppearanceReloadSystem;
    class Equipment;
    class FitPartDef;
    class FitTables;
    class GameObjectManager;
    class Material;
    class MeshComponent;
    class MeshSectionComponent;
    class SceneComponent;
    class SkeletalMeshComponent;

    /** @brief 예약된 조립을 걸음으로 나눠 하는 자리입니다(`CharacterAppearanceComponent::assemble`). */
    ENUM()
    enum class AppearanceAssembleSplit : uint8
    {
        None = 0,      ///< 나누고 있지 않다
        Preparing,     ///< 새 소켓 부품을 하나씩 세우는 중이다
        BodyAssembled, ///< 첫 차림의 앞 절반(`assembleBody`)을 마쳤고 부품이 남았다
        Interrupted    ///< 나눈 사이에 입력이 바뀌었다 — 다음 조립은 나누지 않는다
    };

    /**
     * @class CharacterAppearanceComponent
     * @brief 몸 유닛(같은 오브젝트의 `SkeletalMeshComponent`)에 외형 프리셋을 입힙니다. 외형 데이터는 게임 서비스 `AppearanceDatabase` 에서 가져옵니다.
     * @details - 조립: 프리셋을 시드로 펼치고(`CharacterAppearanceCatalog::expand`), 슬롯 덮어쓰기(`setSlotItem`, 무기 바꾸기에 씀)를 적용해 해석한다.
     *            몸 부품(주인이 비어 있는 첫 스킨드 부품)은 이 오브젝트의 유닛에 메시, 스켈레톤, 머티리얼로 적용한다. 다른 스킨드 부품은 몸을 리더로 따르는 자식 유닛으로 만든다.
     *            자기 리그(`rig`)를 적은 스킨드 부품은 리더를 두지 않고 자기 스켈레톤을 그 리그가 움직인다(스프링 망토, 리그 유닛 `Body` = 몸).
     *          - 리그 유닛: 같은 오브젝트의 후처리 리그에 소켓 에셋을 가진 소켓 부품을 칸 이름의 강체 유닛으로 잇는다(왼손 IK 가 `MainHand` 의 `SupportHand` 를 따른다).
     *          - 부품 풀: 바꾼 소켓 부품과 `destroyOwnerStowingParts` 로 거둔 소켓 부품은 씬의 `SocketPartPoolSubsystem` 에 쉬게 하고, 다음 스폰이 같은 에셋을 꺼낸다.
     *            소켓 부품(`SocketPrefab`)은 프리팹을 스폰해서 `SocketAttachmentComponent` 로 소켓에 붙인다. 다시 조립할 때 같은 부품(주인, 이름, 에셋)은 그대로 둔다.
     *            휘지 않는 스킨드 부품(`deforms="false"`)은 메시 하나(`MeshComponent`, 구간 머티리얼 포함)로, 스프라이트 부품은 `SpriteComponent`(클립 · 그리기 순서 `layer`)로 만들어
     *            같은 길로 소켓에 붙인다(풀에는 쉬지 않는다).
     *          - 구간 머티리얼: 부품 · 변형 · 규칙이 메시 구간 이름마다 머티리얼과 매개변수를 정한다(`ResolvedPart::_listSection`, `ResolvedAppearance::MaterialValue::_section`). 합쳐도 구간마다 머티리얼이 남는다.
     *          - 소켓: 몸과 부품의 소켓 에셋이 하나의 이름 공간을 이룬다(`AppearanceSocketRig`, 예: `MainHand.Muzzle`). 몸의 포즈가 끝난 프레임마다(단계 작업) 부품의
     *            소켓 위치를 고친다. `tryGetSocketWorldTransform` 은 지난 프레임의 포즈와 월드로 답하며, 틱 안에서는 읽기만 한다.
     *          - 체형 · 피팅: 해석의 모프(체형)와, 몸 부품에 피팅 표(`fitTables`)가 있으면 피팅 데이터(`fit`)를 가진 스킨드 부품의 피팅을 베이크한 메시 사본으로 그린다
     *            (`AppearanceMeshPart` — 덮인 삼각형 · 숨김 영역을 빼고 델타와 모프를 레스트에 베이크한다). 원본 메시 · 데이터는 비동기로 읽고, 다 읽힌 틱 뒤에 유닛의
     *            스킨 원본을 바꾼다(`SkeletalMeshComponent::setSkinSourceMesh`). 그동안 새 부품은 숨기고 벗은 스킨드 부품(`_listOutgoingPart`)을 그대로 그려, 거는 프레임에 함께 바꾼다. 원본 메시 · 표 · 피팅 데이터가 다시 읽히면 다시 조립한다.
     *          - 병합(`_bMergeParts`): 켜면 몸을 따르는 스킨드 부품(자기 리그 · 다른 스켈레톤이 아닌 것)은 오브젝트를 따로 두지 않는다. 몸과 그 부품들의 메시(베이크한 사본이거나 원본)를
     *            구간이 있는 메시 하나로 합쳐(`CharacterMeshUtil::mergeMeshes`) 몸 유닛이 한 번에 스키닝하고, 부품마다 몸 오브젝트의 구간 컴포넌트(`MeshSectionComponent`)가 자기 머티리얼로 그린다.
     *            병합한 메시가 처음 걸리기 전에는 몸을 그리지 않는다(`isMergedMeshAwaited`, 몸 유닛의 등장 대기). 합친 메시는 워커가 낮은 상세 단계(LOD)를 만든다(`CharacterLODSettings::populateLODs` — 단계마다 구간 범위가 있고
     *            구간마다 줄인다, 부품 · `<Section>` 의 `lodDetail` · `lodDropLevel` 규칙). 몸 유닛은 그 단계에서 가중치가 없는 본을 풀지 않는다(본 LOD 자동 마스크).
     *          - 염색: 해석 결과의 머티리얼 값(`Parameter`, 꾸미기의 `MaterialColor` 와 `MaterialScalar`)을 주인의 부품마다 머티리얼 인스턴스에 적용한다.
     *          - 장비: `setEquipment` 로 빌린 장비(`Equipment`)의 슬롯이 프리셋의 장비 구성을 덮는다. 해석은 외형 상태(`CharacterAppearanceState`)가 하고,
     *            장비 · 데이터 · 입력의 버전이 그대로이면 다시 해석하지 않는다. 지난 해석에 붙어 있다가 떨어져 나간 소켓 부품은 지우지 않고 물리로 뗀다
     *            (`SocketAttachmentComponent::release( Physics )`, 해석의 충격 힌트가 시작 속도). 물리 바디가 없는 부품은 알리고 지운다.
     *          - 틱 안 호출: 구조를 바꾸는 일(스폰, 부착)은 틱 뒤로 미룬다. 그래서 바꾸는 함수는 언제 불러도 된다.
     *          - 여럿이 한꺼번에 갈아입기: 이미 온전히 입은 캐릭터의 다시 조립과 메시 걸기는 프레임당 시간 상한(`AppearanceJobSystem`)을 넘으면 다음 프레임으로 미룬다.
     *            그동안 지난 차림을 그린다(언리얼 Mutable 도 캐릭터 갱신을 줄 세워 나눠 건다). 바꾼 직후의 부품 · 해석은 아직 지난 차림일 수 있다. 리플레이를 기록하거나 트는 동안은 미루지 않는다.
     *          - 스폰한 부품과 조립이 붙인 구간 컴포넌트는 상태의 파생이라 세이브 · 스냅숏에 싣지 않는다(`setTransient`). 불러오면 받은 상태로 다시 조립한다.
     */
    REFLECT( Category = "Character", DisplayName = "Character Appearance", Tooltip = "Assembles an appearance preset: body mesh, equipment on sockets and dye" )
    class SW_GAME_API CharacterAppearanceComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CharacterAppearanceComponent );

        /**
         * @class BodySurface
         * @brief 몸 표면 상태(젖음 · 흙 · 피 · 찢김)와 그것을 머티리얼에 올리는 바인딩입니다. 채널 파일이 비어 있으면 채널이 없는 꺼진 상태입니다.
         * @details 게임플레이가 `getState` 로 영역 값을 정하고 맞은 위치에 스탬프를 찍는다. 컴포넌트의 틱이 감쇠시키고 바뀐 프레임에 부품 메시마다 올린다.
         */
        class BodySurface
        {
        public:
            BodySurface();

            /** @brief 채널을 가지고 있으면 true 입니다. */
            bool                         isActive() const { return _state.getChannels().empty() == false; }
            CharacterSurfaceState&       getState() { return _state; }
            const CharacterSurfaceState& getState() const { return _state; }
            /** @brief 마지막 `rebuild` 에 넘긴 피팅 표의 영역 수입니다(표가 없으면 0 — 상태는 그때도 영역 하나를 둔다). */
            uint32 getFitRegionCount() const { return _fitRegionCount; }

            /**
             * @brief 표면 상태를 채널 파일 @p channels, 피팅 표의 영역 수, 부품 수에 맞춥니다. 파일이 비면 끄고, 같은 파일 · 같은 영역 수 · 충분한 부품 칸이면 값을 지키며, 아니면 처음부터 다시 만듭니다.
             *        읽지 못하면 오류를 남기고 끕니다(말없이 다른 채널을 쓰지 않는다). @p presetID 는 오류 글의 이름입니다.
             */
            void rebuild( const AssetRef<SurfaceChannelTable>& channels, uint32 fitRegionCount, uint32 partCount, const CatalogKey<CharacterAppearanceDef>& presetID );
            /** @brief 끕니다 — 마스크 텍스처를 놓고 상태 · 읽은 채널 · 영역 수를 비운다(다음 `rebuild` 가 처음부터 만든다). */
            void clear();
            /** @brief 마지막으로 올린 뒤 상태가 바뀌었으면 true 입니다. */
            bool isUploadNeeded() const { return isActive() && _uploadedRevision != _state.getRevision(); }
            /** @brief 채널 스칼라 · 영역 벡터 · 부품 @p partIndex 의 마스크를 메시의 머티리얼에 올립니다. 머티리얼이 아직 없으면 false 입니다. */
            [[nodiscard]] bool tryUpload( uint64 ownerKey, uint32 partIndex, MeshComponent& mesh );
            /** @brief 지금 상태를 모든 메시에 올렸다고 적습니다. 같은 번호는 다시 올리지 않습니다. */
            void markUploaded() { _uploadedRevision = _state.getRevision(); }
            /** @brief 상태가 그대로여도 다음 틱에 다시 올리게 합니다(그리는 메시가 바뀌었다). */
            void requestUpload();

        private:
            CharacterSurfaceState   _state;
            CharacterSurfaceBinding _binding;          ///< 상태를 부품 머티리얼에 올리고 마스크 텍스처를 쥔다
            string                  _loadedChannels;   ///< 지금 상태가 읽은 채널 파일 경로(바뀌었는지 가른다)
            uint64                  _uploadedRevision; ///< 머티리얼에 마지막으로 올린 상태 번호
            uint32                  _fitRegionCount;
        };

        /**
         * @class BodyShape
         * @brief 체형 축(`bodyShapes` 의 축 값 = 꾸미기 `BoneProportion` 드라이브 + 플레이 중 상태)과 그것이 정한 본 비율 · 몸 모프 · 발 들림입니다.
         */
        class BodyShape
        {
        public:
            BodyShape();

            /** @brief 체형 축이 정한 본 비율입니다. 단계 작업이 몸 포즈 위에 겹칩니다. 비어 있으면 비율이 없습니다. */
            const BoneProportion& getProportion() const { return _proportion; }
            /** @brief 몸 포즈에 겹칠 때(`BoneProportion::applyToPose` 가 본 번호를 기억한다). */
            BoneProportion& getProportion() { return _proportion; }
            /** @brief 체형 축이 정한 몸 모프 가중치입니다. 구울 때 해석의 모프에 더합니다. */
            const vector<RigNamedWeight>& getMorphs() const { return _listMorph; }
            /** @brief 체형 축 데이터의 발 들림 축(`footLiftAxis` — 굽 높이 채널)이 정한 발 들림(m)입니다. 몸 동작(`CharacterBodyDynamicsComponent`)이 발 디딤 IK 입력으로 넘긴다. */
            float32 getFootLift() const { return _footLift; }
            /** @brief 쥔 체형 축 데이터가 다시 읽혔으면 true 입니다(본 비율 · 모프를 다시 풀어야 한다). */
            bool isStale() const { return _shapeSet != nullptr && _reload.isStale(); }
            /** @brief 플레이 중 상태가 더한 축 값입니다(조립 키에 든다). */
            const vector<BodyShapeValue>& getRuntimeValues() const { return _listRuntimeValue; }

            /** @brief 플레이 중 상태가 더하는 축 값을 둡니다. 값이 바뀌었으면 true 입니다(다음 `evaluate` 가 쓴다). */
            [[nodiscard]] bool setRuntimeValue( const hashed_string& channel, float32 value );
            /** @brief `setRuntimeValue` 로 둔 값입니다. 둔 적이 없으면 빈 값입니다. */
            optional<float32> findRuntimeValue( const hashed_string& channel ) const;
            /**
             * @brief 해석의 체형 축 값(`ResolvedBoneProportion`, 주인이 빈 것)과 플레이 중 값을 몸 부품 @p bodyPart 의 체형 축 데이터(`bodyShapes`)로 풉니다.
             * @details 축 값이 있는데 몸 부품에 `bodyShapes` 가 없거나 읽지 못하면, 또는 모르는 축 이름이 있으면 오류를 남깁니다(슬라이더가 조용히 아무것도 안 하지 않게).
             */
            void evaluate( const ResolvedAppearance& resolved, int32 bodyPart, const SkeletalMeshComponent& body, const CatalogKey<CharacterAppearanceDef>& presetID );

        private:
            BoneProportion                 _proportion;
            vector<RigNamedWeight>         _listMorph;
            vector<BodyShapeValue>         _listRuntimeValue; ///< 플레이 중 상태가 더하는 축 값
            SharedAssetRef<BodyShapeSet>   _shapeSet;         ///< 쥐고 있는 체형 축 데이터(핫 리로드 판정)
            AssetReloadWatch<BodyShapeSet> _reload;           ///< `evaluate` 가 본 `SharedAssetCache<BodyShapeSet>` 의 다시 읽은 횟수
            float32                        _footLift;
        };

        /**
         * @class MeshAssembly
         * @brief 베이크한 메시(체형 · 피팅 · 병합)의 재료를 읽고 워커에서 짓는 차례입니다 — `request` → (다 읽음) `tryQueueStep` · `takeQueuedStep` → `startBuild` → (다 지음) `tryQueueStep` · `takeQueuedStep` → `takeBuild`. 유닛에 거는 일은 컴포넌트가 합니다.
         * @details 새 `request` 는 앞의 것을 버린다. 원본 내용 id 는 짓기를 시작할 때 적으므로, 그 전(`isAwaiting`)에는 낡음을 판정하지 않는다.
         */
        class MeshAssembly
        {
        public:
            MeshAssembly();

            /** @brief 재료 · 짓기 · 걸 차례를 기다리는 중이면(씬의 에셋 대기 목록에 걸려 있다) true 입니다. */
            bool isAwaiting() const { return _bPending == SW_TRUE; }
            /** @brief 요청한 것 가운데 아직 읽는 것이 있으면 true 입니다. */
            bool isLoading() const;
            /** @brief 베이크한 메시의 재료(원본 메시 · 피팅 표 · 피팅 데이터)가 다시 읽혔으면 true 입니다. */
            bool isStale() const;
            /** @brief 짓기를 이미 냈으면 true 입니다. */
            bool isBuildStarted() const { return _build != nullptr; }
            /** @brief 유닛이 베이크한 메시를 그리면 true 입니다 — 구울 것이 없어져도 원본으로 되돌려야 한다. */
            bool isBakedApplied() const { return _bBakedApplied == SW_TRUE; }
            void setBakedApplied( bool bApplied ) { _bBakedApplied = bApplied ? SW_TRUE : SW_FALSE; }
            /** @brief 몸 유닛이 합친 메시를 그리고 구간 이름을 가졌으면 true 입니다 — 합치지 않게 되면 되돌려야 한다. */
            bool isMergedApplied() const { return _bMergedApplied == SW_TRUE; }
            void setMergedApplied( bool bApplied ) { _bMergedApplied = bApplied ? SW_TRUE : SW_FALSE; }
            /**
             * @brief 지난 조립이 푼 피팅 결과입니다(캐릭터 편집 창의 피팅 확인 표시). 미리보기 입히기(`previewSelection`)만 남깁니다 — 게임의 조립은 같은 차림이 구운 메시를 나누므로
             *        (`AppearanceBakedMeshCache`) 풀지 않을 때가 있어 결과를 두지 않는다. 풀어 본 적이 없으면 nullptr 입니다.
             */
            const FitResult* getLastFitResult() const { return _lastFitResult.get(); }

            /** @brief 읽던 것과 짓던 것을 버립니다. 도는 태스크는 자기 참조로 끝까지 돌고 결과를 버린다. */
            void cancel();
            /** @brief 몸 부품 @p bodyPart 의 피팅 표와 부품 @p listPartIndex(몸이 먼저)의 원본 메시 · 피팅 데이터를 요청합니다. */
            void request( const ResolvedAppearance& resolved, int32 bodyPart, const vector<uint32>& listPartIndex, const CatalogKey<CharacterAppearanceDef>& presetID );
            /**
             * @brief 읽은 것으로 짓기 입력을 채워(캐시 찾기 · 같은 차림을 짓는 중인 것 나누기 포함) 워커 태스크로 냅니다(`CharacterAppearanceMeshBuild`). 게임 스레드입니다.
             * @param listShapeMorph 체형 축이 정한 몸 모프. 해석의 모프에 더해 굽는다.
             * @param listMergePart 한 메시로 합칠 부품 번호(몸 포함). 비면 합치지 않습니다.
             * @param bPreview 구운 메시 캐시를 건너뛰고 피팅 결과를 남깁니다.
             */
            void startBuild( const ResolvedAppearance& resolved, int32 bodyPart, const vector<RigNamedWeight>& listShapeMorph, const CharacterBoneArray& bindBones,
                             const vector<uint32>& listMergePart, bool bPreview, const CatalogKey<CharacterAppearanceDef>& presetID );
            /** @brief 게임 스레드의 다음 걸음(다 읽은 것의 짓기 내기 · 다 지은 것의 걸기)이 준비됐으면 한 번 true 입니다. 부른 쪽이 줄을 세우고, `takeQueuedStep` 이 꺼낼 때까지 false 입니다. */
            [[nodiscard]] bool tryQueueStep();
            /** @brief 줄에 선 걸음을 꺼냅니다. 줄에 선 뒤 새 요청이 들어왔거나 버렸으면 false 입니다 — 새 요청이 다시 줄을 선다. */
            [[nodiscard]] bool takeQueuedStep();
            /** @brief 다 지은 것을 꺼내 기다림을 끝내고 캐시(미리보기면 피팅 결과)에 남깁니다. 짓기를 낸 뒤(`isBuildStarted`)의 걸음에서만 부릅니다. */
            [[nodiscard]] shared_ptr<CharacterAppearanceMeshBuild> takeBuild();

        private:
            /** @brief 스킨드 부품 하나의 로드입니다(원본 메시 · 피팅 데이터). 준비된 핸들이 원본을 쥔다. */
            struct PartLoad
            {
                MeshHandle                    _mesh{};
                SharedAssetHandle<FitPartDef> _fit{};             ///< 피팅 데이터가 없는 부품이면 요청이 없다
                IdentityToken                 _sourceContentID{}; ///< 구울 때의 원본 내용 토큰. 바뀌면(메시 핫 리로드) 다시 조립한다
                uint32                        _partIndex{ 0 };
            };

        private:
            vector<PartLoad>                         _listLoad;      ///< 부품 로드(몸이 먼저)
            SharedAssetHandle<FitTables>             _tablesLoad;    ///< 몸의 피팅 표 로드. 표가 없으면 요청이 없다
            shared_ptr<CharacterAppearanceMeshBuild> _build;         ///< 워커에서 짓는(또는 다 지어 걸기를 기다리는) 조립
            shared_ptr<FitResult>                    _lastFitResult; ///< 지난 미리보기 조립이 푼 피팅 결과
            AssetReloadWatch<FitTables>              _tablesReload;  ///< 마지막으로 구울 때 본 피팅 표 캐시의 다시 읽기(굽기 키에 든다)
            AssetReloadWatch<FitPartDef>             _partReload;    ///< 마지막으로 구울 때 본 피팅 데이터 캐시의 다시 읽기(굽기 키에 든다)
            uint32                                   _fitResultRevision;
            uint8                                    _bPending       : 1;
            uint8                                    _bStepQueued    : 1; ///< 다음 걸음이 `AppearanceJobSystem` 의 줄에 서 있다
            uint8                                    _bBakedApplied  : 1;
            uint8                                    _bMergedApplied : 1;
            [[maybe_unused]] uint8                   _reservedFlags  : 4;
        };

        /** @brief 자기 리그를 가진 스킨드 부품(`ItemVisual` 부품의 `rig`)에 몸을 이어 주는 리그 유닛 이름입니다 — 리그 데이터가 `"unit": "Body"` 로 몸 뼈를 가리킨다. */
        static constexpr const utf8* kBodyRigUnit = "Body";

        explicit CharacterAppearanceComponent( GameObject& owner );
        ~CharacterAppearanceComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onPropertyChanged( PropertyName propertyName ) override;
        /**
         * @brief 표면 상태를 감쇠시키고 피부 층을 굽습니다. 그런 일이 없으면(`isTickNeeded`) 주 틱에서 빠지고, 조립 · 시작 · 풀 반환 · 표면 채널 바꾸기가 다시 켭니다.
         * @details 에셋 핫 리로드 대조는 틱이 아니라 `AppearanceReloadSystem` 이 다시 읽기 판이 오른 뒤에만 한다(`updateReloadedAssets`).
         */
        void onTick( TickContext& context ) override;

        /** @brief 프리셋과 시드를 바꾸고 다시 조립합니다. 슬롯 덮어쓰기는 그대로 둡니다. 선택으로 입히던 것(`applySelection` · `previewSelection`)은 풀고 프리셋 길로 돌아갑니다. */
        FUNCTION( Category = "Appearance", DevCommand )
        void setPreset( const hashed_string& presetID, uint32 seed = 0 );
        /** @brief 지금 입히려는 프리셋 id 입니다(`setPreset` 이나 프로퍼티가 정한 값 — 조립이 끝났는지와 상관없다). */
        const hashed_string& getPresetID() const { return _presetID.key(); }
        /** @brief 프리셋의 무작위 선택 시드입니다. */
        int32 getSeed() const { return _seed; }
        /** @brief 슬롯의 아이템을 덮어쓰고 다시 조립합니다. 빈 아이템이면 슬롯을 비웁니다. 같은 값이면 아무것도 하지 않습니다. */
        FUNCTION( Category = "Appearance", DevCommand )
        void setSlotItem( const hashed_string& slot, const hashed_string& itemID = hashed_string{} );
        /**
         * @brief 미리보기 입히기 — 프리셋 id 대신 외형 선택 @p selection 을 데이터 @p database 로 조립합니다. 게임 서비스가 없는 씬(에디터 미리보기 창)이 씁니다.
         * @details 게임과 같은 길로 조립한다 — 미리보기 씬도 플레이하고 틱해야 한다(`ScenePreviewPolicy::_bPlay`, 언리얼 FPreviewScene). 플레이하지 않는 씬이면 오류를 남기고 입히지 않는다.
         *          시작 전(방금 붙인 컴포넌트)이면 `onBeginPlay` 가 조립하고, 베이크한 메시는 틱이 받아 건다. 한 번 부르면(`setPreset` 이 풀기 전까지) 이 컴포넌트는 프리셋 id 와
         *          게임 서비스 `AppearanceDatabase` 를 보지 않고 이 선택 · 데이터로만 조립한다(두 길이 섞이지 않는다). @p database 는 빌린 것이라 컴포넌트보다 오래 살아야 한다.
         *          선택을 펼치며 버리거나 되돌린 것(`AppearanceSelectionReport`)은 경고로 남긴다.
         */
        void previewSelection( const AppearanceSelection& selection, const AppearanceDatabase& database );
        /**
         * @brief 게임 입히기 — 플레이어의 외형 선택 @p selection(캐릭터 생성 · 저장한 프리셋 · 공유 코드 · 네트워크 동기화)을 게임 서비스 `AppearanceDatabase` 로 조립합니다.
         * @details `previewSelection` 과 같은 펼침이되 게임 길이다 — 구운 메시 캐시와 짓는 중인 같은 차림을 나누고 피팅 결과를 남기지 않는다(언리얼 Mutable 의 런타임 인스턴스 갱신).
         *          예전에는 게임에 선택을 입힐 길이 없어 미리보기 길(캐시를 건너뜀)을 써야 했고, 그 뒤의 `setPreset` 은 소리 없이 무시됐다.
         *          시작 전이면 `onBeginPlay` 가 조립한다. 슬롯 덮어쓰기(`setSlotItem`)는 그 위에 그대로 덮는다.
         */
        void applySelection( const AppearanceSelection& selection );
        /**
         * @brief 슬라이더 값 하나를 바꿔 게임 선택으로 입힙니다(캐릭터 생성 화면). 대칭 짝도 함께 바뀝니다.
         * @return 아직 조립하지 않아 담을 선택이 없거나, 스키마에 없는 매개변수거나, 슬라이더가 아니면 알리고 false 입니다(입은 모습은 그대로다).
         */
        FUNCTION( Category = "Appearance", DevCommand )
        bool applySliderValue( const hashed_string& parameter, float32 value );
        /** @brief 색(rgba) 값 하나를 바꿔 게임 선택으로 입힙니다(염색). 실패는 `applySliderValue` 와 같습니다. */
        FUNCTION( Category = "Appearance", DevCommand )
        bool applyColorValue( const hashed_string& parameter, const float4& color );
        /** @brief 고르기 · 부착 값 하나를 항목 @p option 으로 바꿔 게임 선택으로 입힙니다(머리 모양 · 옷). 없는 항목이면 알리고 false 이고, 나머지 실패는 `applySliderValue` 와 같습니다. */
        FUNCTION( Category = "Appearance", DevCommand )
        bool applyOptionValue( const hashed_string& parameter, const hashed_string& option );
        /**
         * @brief 배치할 수 있는 피부 층(문신 · 흉터 · 바디 페인트)을 피부 UV (@p u, @p v)에 크기 @p scale, 각 @p degrees 로 놓습니다. 없으면 층 종류의 기본 색으로 맨 위에 더하고, 있으면 옮깁니다.
         * @return 층이 없거나 배치를 받지 않거나 아직 입지 않았으면 알리고 false 입니다.
         */
        FUNCTION( Category = "Appearance", DevCommand )
        bool placeSkinLayer( const hashed_string& layer, float32 u, float32 v, float32 scale, float32 degrees );
        /** @brief 피부 층 @p layer 를 지웁니다. 그 층이 없으면 false 입니다. */
        FUNCTION( Category = "Appearance", DevCommand )
        bool removeSkinLayer( const hashed_string& layer );
        /**
         * @brief 지금 입히려는 모습을 전체 선택으로 담습니다(저장 · 공유 코드 · 편집의 입력). 선택 길이면 요청한 선택 위에 슬롯 덮어쓰기를 얹은 것이라 조립 전에도 맞고,
         *        프리셋 길이면 지난 조립의 펼친 프리셋(덮어쓰기 포함)입니다. 조립이 예약돼 있으면 지금 프리셋을 다시 펼쳐 담고, 조립한 적도 예약한 적도 없으면 빈 선택입니다.
         */
        void captureSelection( AppearanceSelection& outSelection ) const;
        /** @brief 고른 목소리의 타자음 이벤트(고르기 항목의 `voiceSound`)입니다. 스키마에 그런 항목이 없거나 고르지 않았으면 비어 있습니다. */
        hashed_string findVoiceSound() const;
        /**
         * @brief 장비를 빌립니다. 그 슬롯이 프리셋의 장비 구성을 덮어씁니다(슬롯 덮어쓰기 `setSlotItem` 은 그 위에 다시 덮는다). 다시 조립을 예약합니다.
         * @details 소유하지 않습니다 — 장비가 사라지기 전에 nullptr 로 부릅니다. 끼기 · 벗기 뒤에 같은 포인터로 다시 부르면 다시 조립하고, 장비의 버전이 그대로이면 해석은 건너뜁니다.
         */
        void setEquipment( const Equipment* pEquipment );
        /**
         * @brief 지금 입힐 외형의 전개(프리셋 · 선택)입니다 — 장비가 조립 전에 캐릭터 조건(몸 종류 · 체형 · 태그)을 알 때 부릅니다. 보관한 세이브 상태가 있으면 먼저 겁니다.
         * @return 외형이 정해지지 않았거나 데이터가 없거나 펼치지 못하면 false 입니다.
         */
        [[nodiscard]] bool tryComputeSpec( ExpandedAppearance& outSpec );
        /** @brief 몸과 부품을 보이거나 숨깁니다. 1인칭에서 몸을 숨길 때 씁니다. */
        void setPartsVisible( bool bVisible );
        /** @brief 칸 하나를 숨기거나 다시 보입니다(`setHiddenSlots` 목록의 한 칸만 바꾼다). */
        FUNCTION( Category = "Appearance", DevCommand )
        void setSlotHidden( const hashed_string& slot, bool bHidden );
        /** @brief 주 화면에서 감춘 부품 수입니다(1인칭의 머리 부품). 진단과 감시 값에 씁니다. */
        FUNCTION( Watch = "Appearance.FirstPersonHiddenParts", Tooltip = "Parts hidden from the main view while the object is seen in first person" )
        uint32 countPartsHiddenFromMainView() const;
        /** @brief 스폰한 부품 오브젝트를 모두 지웁니다(풀에도 남기지 않는다). 다음 조립에서 다시 스폰합니다. */
        void despawnParts();
        /**
         * @brief 캐릭터 오브젝트(이 컴포넌트의 주인)를 지웁니다. 지우기 전에 소켓 부품을 씬의 부품 풀(`SocketPartPoolSubsystem`)에 쉬게 하고(다음 캐릭터의 조립이 같은
         *        에셋을 꺼내 쓴다), 나머지(스킨드 부품, 물리로 떨어진 부품)는 지웁니다. 틱 안이면 둘 다 틱 뒤에 합니다.
         * @details 한 함수인 까닭: 붙은 부품은 캐릭터의 자식이라, 캐릭터를 먼저 지우면 함께 지울 예정이 되어 풀에 넣을 수 없다. 그냥 `destroyGameObject` 로 지우면
         *          부품은 끝날 때 함께 지워진다(풀을 쓰지 않을 뿐 틀리지는 않는다).
         */
        void destroyOwnerStowingParts();
        /**
         * @brief 풀 반환: 소켓 부품을 씬의 부품 풀에 쉬게 하고(물리로 떨어진 무기는 부품 풀이 받지 않아 지운다) 표면 상태(피 · 흙)를 비웁니다.
         * @details 다시 입히기는 다시 켜진 뒤다 — 꺼낸 쪽이 `setPreset` 을 부르면 그 조립 하나로, 부르지 않으면 다시 켜진 첫 틱이 지금 프리셋으로 입힌다(떨어진 무기도 다시 장착된다).
         *          갓 스폰한 것(시작 전)은 부품이 없어 바꿀 것이 없다.
         */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;

        /**
         * @brief 이름(접두어 포함, 예: `MainHand.Muzzle`, `Eyes`)의 소켓 월드 변환입니다. 지난 프레임의 몸 포즈와 부품 월드로 계산합니다.
         * @return 조립 전이거나 이번 외형에 없는 소켓이면 false 입니다.
         */
        [[nodiscard]] bool tryGetSocketWorldTransform( const hashed_string& fullName, float4x4& outWorldTransform ) const;
        /** @brief 이름의 몸 소켓을 몸의 바인드(레퍼런스) 포즈로 계산한 유닛 공간 변환입니다. 눈높이처럼 흔들리면 안 되는 값에 씁니다. */
        [[nodiscard]] bool tryGetBindSocketTransform( const hashed_string& fullName, float4x4& outUnitTransform ) const;
        /** @brief 지난 해석 결과입니다. */
        const ResolvedAppearance& getResolvedAppearance() const { return _state.getResolved(); }
        /** @brief 몸 표면 상태(젖음 · 흙 · 피 · 찢김)입니다. */
        BodySurface&       surface() { return _surface; }
        const BodySurface& surface() const { return _surface; }
        /** @brief 체형 축과 그것이 정한 본 비율 · 발 들림입니다. */
        const BodyShape& bodyShape() const { return _bodyShape; }
        /** @brief 베이크한 메시를 짓는 일의 상태와 지난 피팅 결과입니다. */
        const MeshAssembly& meshAssembly() const { return _meshAssembly; }
        /** @brief 표면 위의 한 자리입니다(`traceSurface`). */
        struct SurfaceSpot
        {
            float2  _uv{};
            float32 _distance{ 0.0f };
            uint32  _part{ 0 };
        };
        /**
         * @brief 광선(@p origin, 단위 @p direction)이 지금 포즈의 표면과 @p maxDistance 안에서 처음 맞는 부품 · UV 를 찾습니다. 탄착 · 근접 타격을 마스크에 찍는 쪽이 씁니다.
         * @param bClothing 참이면 옷(살이 아니고 머티리얼이 찢김 칸 `_surfaceTear` 를 가진 구간 — 옷 · 신발, 머리카락은 빠진다)만, 거짓이면 살(몸 부품과 살 머티리얼 구간 — 옷에 딸린 드러난 팔 · 손)만 봅니다. 옷을 뚫은 탄은 두 번 찾아 옷과 살에 따로 찍는다.
         */
        [[nodiscard]] optional<SurfaceSpot> traceSurface( const float3& origin, const float3& direction, float32 maxDistance, bool bClothing );
        /**
         * @brief 플레이 중에 바뀌는 몸 상태(체중 등)의 체형 축 값 하나를 둡니다. 프리셋 · 선택이 정한 값에 더합니다. 값이 바뀌었으면 다시 조립합니다.
         * @details 저장하지 않습니다 — 값을 정하는 쪽(`NeedsComponent`)이 제 상태에서 다시 넘깁니다. 틱 안에서 부르면 @p pContext 를 줍니다(조립을 틱 뒤로 미룬다).
         */
        void setRuntimeBodyChannel( const hashed_string& channel, float32 value, TickContext* pContext = nullptr );
        /** @brief `setRuntimeBodyChannel` 로 둔 값입니다. 둔 적이 없으면 빈 값입니다. */
        FUNCTION( Watch = "Appearance.BodyChannel", Tooltip = "Runtime body shape value of the channel named key (weight...)" )
        optional<float32> findRuntimeBodyChannel( string_view channel ) const;
        /** @brief 조립한 횟수입니다. 진단과 테스트에 씁니다. */
        FUNCTION( Watch = "Appearance.AssembleCount", Tooltip = "Times the appearance assembled (cumulative)" )
        uint32 getAssembleCount() const { return _assembleCount; }
        /** @brief 이 컴포넌트가 조립에 쓰는 외형 데이터입니다(미리보기 데이터, 아니면 게임 서비스). 없으면 nullptr 입니다. */
        const AppearanceDatabase*        findDatabase() const;
        static constexpr StateFormatDesc kStateFormat{ "CAPP" };
        /**
         * @brief `ComponentStateCodec` 계약: 게임 중 꾸민 모습을 게임 세이브에 싣습니다: 게임 선택(`applySelection`: 공유 코드, 판이 따로 있어 옛 판을 읽는다)과 슬롯 덮어쓰기.
         * @details 프리셋 id · 시드는 프로퍼티라 씬과 함께 실린다. 미리보기 입히기(편집기 데이터)는 싣지 않는다. 장비 인스턴스(아이템 염색)는 `CharacterEquipmentComponent` 가 싣는다.
         *          읽기는 외형 데이터가 있어야 해 시작(또는 같은 오브젝트가 사양을 묻는 `tryComputeSpec`) 뒤에만 한다. 그 전 바이트는 `_restore` 가 든다.
         */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );
        SW_DEFERRED_STATE_RESTORE( _restore );
        /** @brief 시작 뒤에 되돌린 선택으로 다시 조립합니다. */
        void onStateApplied( bool bRestored ) override;

        /** @brief 지금 스폰해 둔 부품 오브젝트입니다. */
        void collectPartObjects( vector<GameObjectHandle>& outListObject ) const;
        /**
         * @brief 칸 @p slot 에 소켓으로 붙인 첫 부품 오브젝트입니다(무기 칸의 총). 칸이 비었거나 아직 조립하지 않았으면 빈 손잡이입니다.
         * @details 1인칭 시점 무기처럼 같은 아이템을 몸 밖에서 한 번 더 보이는 쪽이 메시 · 머티리얼을 이 부품에서 읽는다 — 외형 데이터가 하나의 원본이다.
         */
        GameObjectHandle findSlotPartObject( const hashed_string& slot ) const;
        /** @brief 이름이 @p partName 인 첫 부품 오브젝트입니다(몸에 합친 부품은 오브젝트가 없다). 없으면 빈 손잡이입니다 — 감시 값이 부품의 리그를 읽는다. */
        GameObjectHandle findPartObject( const hashed_string& partName ) const;

    protected:
        /** @brief 핫 리로드 대조와 한꺼번에 몰린 일 나누기의 프레임 시스템을 붙입니다. */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 씬의 에셋 대기 목록에서 빠지고(`PrimitiveRegistry::addAssetWaiter`), 마지막 컴포넌트면 프레임 시스템을 뗍니다. */
        void onUnregister( GameObjectManager& manager ) override;

    private:
        friend class AppearanceReloadSystem; // 핫 리로드 대조(`updateReloadedAssets`)를 부른다
        friend class AppearanceJobSystem;    // 줄에 선 일(`runScheduledAssemble` · `runQueuedJob`)을 부른다

        /** @brief 꾸미기 값 하나를 스키마에 맞춰 지금 선택에 넣고 입힙니다. 매개변수의 값 꼴이 @p valueType 가 아니면 알리고 false 입니다. */
        [[nodiscard]] bool applyCustomization( const CustomizationValue& value, CustomizationValueType valueType );
        /**
         * @brief 이 칸(부품 주인 — 슬롯 또는 꾸미기 매개변수)들의 부품을 숨깁니다. 몸과 다른 칸은 `setPartsVisible` 을 따릅니다. 빈 목록이면 숨기는 칸이 없습니다.
         * @details 1인칭에서 몸은 보이고 머리 칸 · 손 무기 칸만 숨길 때 쓴다. 다시 조립해도(장비 바꿈) 목록을 지킨다.
         */
        void setHiddenSlots( const vector<hashed_string>& listSlot );
        /**
         * @brief 1인칭으로 보이는 동안 `_listFirstPersonHiddenSlot` 주인의 부품(투구 · 머리카락 · 얼굴 장식)을 주 화면에서만 감춥니다 — 그림자 · 캡처에는 남습니다. `_listViewModelSlot` 주인(손 무기)은 그림자도 뺍니다.
         * @details 카메라 모드가 `MeshComponent::setFirstPersonViewOnObject` 로 알리고 `GameObjectEvents::_firstPersonViewChanged` 로 받는다. 다시 조립한 부품도 지금 시점을 따른다.
         */
        void handleFirstPersonViewChanged( const bool& bFirstPerson );

        /**
         * @brief 합칠 부품이 있는데(@p bHasMergedParts) 몸 유닛이 아직 합친 메시를 그리지 않고(@p bMeshMerged 거짓) 그 조립이 읽거나 짓거나 걸기를 기다리는 중이면(@p bAssemblyInFlight) true 입니다.
         * @details 그동안 몸 유닛은 나타나지 않는다(소켓 작업의 `pollAnimationAssetsReady` 가 거짓 — 렌더 후보 · 스킨 변형에서 빠진다). 예전에는 합친 메시가 걸리기 전 한 프레임에
         *          원본 몸을 LOD 없이 그려, 같은 메시 캐릭터를 수백 명 한꺼번에 스폰하면 스킨 변형 풀이 넘쳤다(locomotion_2d 494 명에서 `MeshDeformPoolLimit`).
         *          에디터 숨김 · 사진 모드의 `GameObject::setRenderHidden` 과 섞지 않고 스폰의 "준비된 뒤 나타난다" 길(`MeshComponent::holdFadeUntilReady`)을 쓴다.
         *          이미 합친 몸을 다시 조립하는 동안은 지난 합친 메시(LOD 있음)를 그대로 그린다. 조립이 합치지 못하고 끝나면(오류) 기다림이 풀려 원본 몸이 나타난다.
         *          언리얼 Mutable 은 생성 전 자리 메시(참조 메시 · 없음)를 고르게 하는데, 여기는 "없음" 하나다 — 원본 몸은 부품 없는 맨몸이라 자리 메시로 쓸 수 없다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool isMergedMeshAwaited( bool bHasMergedParts, bool bMeshMerged, bool bAssemblyInFlight )
        {
            return bHasMergedParts && bMeshMerged == false && bAssemblyInFlight;
        }

        /**
         * @brief 부품을 베이크가 걸릴 때까지 숨길지입니다 — 베이크를 기다려야 하는 스킨드 부품(@p bWaitsForMesh)을 아직 그린 적이 없고(@p bWorn 거짓) 조립이 도는 중입니다.
         * @details 피팅 전의 옷은 몸을 뚫고 나온다. 이미 그리던 부품은 다시 조립하는 동안 지난 메시를 그대로 그린다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool isFitAwaited( bool bWaitsForMesh, bool bWorn, bool bAssemblyInFlight ) { return bWaitsForMesh && bWorn == false && bAssemblyInFlight; }
        /** @brief 살을 그리는 머티리얼(산란 엽, 눈 · 그물 아래층 제외)이면 true 입니다. 스타킹은 살 위의 옷이다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool isSkinMaterial( const Material& material );

    private:
        /** @brief 스폰한 부품 하나입니다. */
        struct SpawnedPart
        {
            GameObjectHandle               _object{};
            hashed_string                  _owner{};
            hashed_string                  _partName{};
            hashed_string                  _asset{};
            hashed_string                  _material{};    ///< 부품이 입은 머티리얼(비면 메시 · 프리팹의 것). 바뀌면 다른 부품이다
            optional<PrimitiveRenderFlags> _renderFlags{}; ///< 부품이 정한 렌더 깃발(비면 메시 · 프리팹의 것). 바뀌면 다른 부품이다 — 저작한 값으로 되돌릴 필요가 없다
            uint32                         _partIndex{ 0 };
            uint32                         _holderUnit{ AppearanceSocketRig::kNoUnit }; ///< 붙은 유닛(몸이면 0). 몸이면 포즈마다 위치를 고친다
            ResolvedAppearancePlacement    _placement{};                                ///< 이번 해석의 소켓 · 오프셋(`attachSocketParts` 가 푼다) — 포즈마다 도는 `refreshSocketTransforms` 가 다시 풀지 않는다
            uint8                          _bSocketPart{ SW_TRUE };                     ///< 소켓에 붙는 부품인지 여부(아니면 몸을 따르는 스킨드 부품)
            uint8                          _bPooled{ SW_FALSE };                        ///< 프리팹에서 스폰한 소켓 부품이라 거둘 때 부품 풀에 쉰다(단단한 조각 · 스프라이트는 아니다)
            uint8                          _bWorn{ SW_FALSE };                          ///< 메시 기다리기를 마치고 차림에 들었다 — 다시 조립하는 동안 숨기지 않고, 벗으면 새 메시가 걸릴 때까지 그린다
            uint8                          _bMerged{ SW_FALSE };                        ///< 몸 메시에 합쳐 구간으로 그린다(오브젝트가 없다). `_listSection` 은 병합한 메시를 건 뒤에 생긴다
            uint8                          _bShown{ SW_TRUE };                          ///< 지난 `applyVisibility` 가 보이게 했다 — 숨겼다 다시 보이면 리그 시뮬레이션을 다시 시작한다
            /**
             * @brief 부품의 구간 컴포넌트입니다. 합친 부품은 조각마다 하나(몸 오브젝트에 붙는다 — `<Section>` 이 없으면 하나), 합치지 않은 스킨드 부품은 둘째 `<Section>` 부터 하나씩
             *        (부품 오브젝트에 붙는다 — 구간 머티리얼만 바뀌면 다시 만들지 않고 이것을 고친다).
             */
            vector<TComponentHandle<MeshSectionComponent>> _listSection{};

            /** @brief 해석 부품 @p part 를 다시 스폰하지 않고 이것으로 쓸 수 있으면 true 입니다. */
            bool matches( const ResolvedPart& part ) const;
        };

        /**
         * @class ReleasedPartList
         * @brief 물리로 떨어져 놓은 소켓 부품의 목록입니다. 해석에서 빠져도 바디가 살아 있어 상태에 싣고 읽을 때 다시 세운다.
         * @details 놓은 차례가 정체다(`recordDerivedOrder` 의 열쇠). 주인보다 오래 살면 그 정체가 끊겨, 끝날 때 · 풀 반환 · 상태를 다시 읽을 때 모두 지운다.
         */
        REFLECT( DevReflect )
        class ReleasedPartList
        {
        public:
            REFLECT_BODY( DevReflect );

            /** @brief 놓은 부품 하나입니다. */
            REFLECT( DevReflect )
            struct Entry
            {
                REFLECT_BODY( DevReflect );
                GameObjectHandle               _object{};
                hashed_string                  _partName{};
                hashed_string                  _asset{};
                hashed_string                  _material{};
                float4x4                       _world{};             ///< 상태를 쓸 때의 월드 자리(읽을 때 그 자리에 세운다)
                float32                        _breakStrain{ 0.0f }; ///< 놓으며 조각낸 변형(0 이면 통째로 놓았다)
                optional<PrimitiveRenderFlags> _renderFlags{};       ///< 부품이 정한 렌더 깃발
            };

            ReleasedPartList();

            const vector<Entry>& getList() const { return _listEntry; }
            /** @brief 방금 놓은 부품을 끝에 더합니다(@p breakStrain 은 조각낸 변형, 통째면 0). 누가 지운 것은 이때 목록에서도 뺍니다. */
            void add( const GameObjectManager& manager, const SpawnedPart& spawned, float32 breakStrain );
            /** @brief 아직 살아 있는 것을 놓은 차례로 담고 지금 월드 자리를 채웁니다(상태 쓰기). */
            void collectLive( const GameObjectManager& manager, vector<Entry>& outListEntry ) const;
            /** @brief 상태에서 읽은 목록으로 바꾸고, @p pManager 가 있으면 같은 차례로 다시 스폰해 그 자리에서 물리로 둡니다. 못 세운 것은 알리고 빈 핸들로 차례만 지킵니다. */
            void restore( GameObjectManager* pManager, vector<Entry>&& listEntry, const CatalogKey<CharacterAppearanceDef>& presetID );
            /** @brief 모두 지웁니다. */
            void destroyAll( GameObjectManager* pManager );

        private:
            vector<Entry> _listEntry;
        };

        /**
         * @class SocketPose
         * @brief 소켓 자리를 푸는 몸 본(바인드 · 지난 포즈 · 이번 평가의 캡처)입니다. 몸의 모델 공간 번호가 그대로면 다시 뜨지 않습니다.
         * @details 지난 포즈는 마무리(`resolve`)까지 그대로 남는다 — 먼저 마무리하는 유닛의 알림 콜백이 `tryGetSocketWorldTransform` 으로 읽는다.
         */
        class SocketPose
        {
        public:
            SocketPose();

            /** @brief 지난 포즈(모델 공간)입니다. */
            const CharacterBoneArray& getBones() const { return _bones; }
            const CharacterBoneArray& getBindBones() const { return _bindBones; }
            /** @brief 이번 프레임에 포즈를 떴거나, 뜬 번호가 몸의 것과 다르면(`rebind` 가 번호를 지웠다 · 못 떴다) true 입니다. */
            bool isStale( const SkeletalMeshComponent& body ) const;

            /** @brief 몸의 스켈레톤 · 메시가 정해진 뒤 바인드 본과 지난 포즈를 새로 잡습니다. 포즈가 아직 없으면 바인드 본 그대로입니다. */
            void rebind( const SkeletalMeshComponent& body );
            /** @brief 워커에서 몸의 모델 공간(묶음을 나누면 묶음의 것)을 떠 둡니다. 본이 지난번 뜬 뒤로 그대로면 뜨지 않습니다. */
            void capture( const SkeletalMeshComponent& body );
            /** @brief 떠 둔 것을 지난 포즈로 삼습니다. 평가 밖이라 떠 둔 것이 없으면 여기서 뜹니다. 몸에 포즈가 없으면 false 입니다. */
            [[nodiscard]] bool resolve( const SkeletalMeshComponent& body );

        private:
            CharacterBoneArray     _bindBones;
            CharacterBoneArray     _bones;
            CharacterBoneArray     _captureBones;      ///< 이번 평가의 포즈. `resolve` 가 `_bones` 와 맞바꾼다
            uint64                 _revision;          ///< 뜬 몸 포즈의 번호(`SkeletalMeshComponent::getModelSpaceRevision`)
            uint8                  _bCaptured     : 1; ///< `_captureBones` 가 아직 `resolve` 에 쓰이지 않았다
            [[maybe_unused]] uint8 _reservedFlags : 7;
        };

    private:
        /** @brief 조립을 틱 뒤(또는 지금)로 예약합니다. 이미 예약되어 있으면 그대로 둡니다. */
        void requestAssemble();
        /** @brief 틱 안에서 조립을 틱 뒤로 예약합니다(쓰기 가능한 매니저를 꺼내지 않는다 — `TickContext`). */
        void requestAssemble( TickContext& context );
        /** @brief 예약된 조립을 `AppearanceJobSystem` 에 넘깁니다(틱 뒤 작업 몸체). @p bCanWait 이고 이번 프레임의 시간이 없으면 줄을 서고(처음 입는 것은 몸을 숨긴다), 아니면 여기서 조립합니다. */
        void startScheduledAssemble( GameObjectManager& manager, bool bCanWait );
        /** @brief 예약된 조립을 돕니다. @p bLimited 면 한 걸음만 하고 돌아올 수 있습니다(`assemble`). */
        void runScheduledAssemble( bool bLimited );
        /** @brief 예약된 조립이 앞 조립의 메시가 걸리기를 기다려야 하면 true 입니다. 프레임당 시간 상한이 있을 때만 따릅니다. */
        bool isAssembleHeldByMesh() const;
        /**
         * @brief `AppearanceJobSystem` 의 줄에서 차례가 왔습니다 — 예약된 조립이나 메시 조립의 다음 걸음을 합니다. 할 일이 없었으면(그 사이 끝났거나 버렸거나 메시를 기다린다) false 입니다.
         * @param bLimited 프레임당 시간 상한이 있으면 true 입니다. 그때는 짓던 메시를 건 뒤에 조립하고, 그 전이면 예약(`_bAssembleScheduled`)을 남긴 채 돌아갑니다.
         */
        [[nodiscard]] bool runQueuedJob( GameObjectManager& manager, bool bLimited );
        /**
         * @brief 펼치고, 해석하고, 조립합니다. 게임 스레드의 틱 밖에서 실행합니다. 지난 조립과 입력이 같고 산출물이 그대로면 해석 뒤에 돌아갑니다.
         * @details 하나가 프레임의 시간보다 길다(첫 차림 약 1.3 ms, 갈아입기 약 1.1 ms). @p bLimited 면 한 걸음만 하고 예약과 나눈 자리(`_assembleSplit`)를 남긴 채 돌아가고, 다음 호출이 잇는다.
         *          걸음은 새 소켓 부품을 하나씩 세워 풀에 쉬게 하기(`prepareSocketPart`) → 몸(`assembleBody`)과 부품(`assembleParts`)이다. 준비하는 동안은 지난 차림 그대로다.
         *          첫 차림은 숨어 있으므로(`isOutfitReady`) 몸과 부품도 나누고, 갈아입기는 반만 바뀐 차림이 보이지 않게 함께 바꾼다(언리얼 Mutable 의 준비 뒤 교체).
         *          나눈 사이에 입력이 바뀌면(`requestAssemble`) 다음 조립은 나누지 않는다. 프레임마다 바뀌는 입력에도 입기를 끝낸다.
         */
        void assemble( bool bLimited );
        /** @brief 조립의 앞 절반입니다 — 해석하고, 몸 · 체형 · 소켓 표를 맞춥니다. 이번에 더 할 것이 없으면(펼치지 못함 · 같은 차림 · @p bCanSplit 이라 부품 하나만 준비함) false 입니다. */
        [[nodiscard]] bool assembleBody( GameObjectManager& manager, SkeletalMeshComponent& body, const AppearanceDatabase& database, bool bCanSplit,
                                         vector<AppearanceDetachEvent>& outListDetachEvent );
        /** @brief 다음 해석(`getNextResolved`)이 새로 드는 소켓 부품 하나를 세워 풀에 쉬게 합니다. 모자란 것이 없거나 세우지 못했으면 false 입니다(`syncParts` 가 마저 세우고 알린다). */
        [[nodiscard]] bool prepareSocketPart( GameObjectManager& manager ) const;
        /** @brief 예약한 조립과 나눈 진행을 함께 거둡니다. */
        void cancelScheduledAssemble();
        /** @brief 나눈 조립에 남은 걸음이 있으면 true 입니다. */
        bool hasAssembleStepLeft() const { return _assembleSplit == AppearanceAssembleSplit::Preparing || _assembleSplit == AppearanceAssembleSplit::BodyAssembled; }
        /** @brief 입력이 바뀌었다고 적습니다 — 나눈 조립은 처음부터, 나누지 않고 다시 합니다. */
        void restartAssembleSplit();
        /** @brief 조립의 뒤 절반입니다 — 부품을 맞추고 붙이고, 머티리얼 · 표면을 올리고, 메시를 요청합니다. */
        void assembleParts( GameObjectManager& manager, SkeletalMeshComponent& body, const vector<AppearanceDetachEvent>& listDetachEvent );
        /**
         * @brief 조립 결과를 정하는 입력의 키입니다. 지난 조립의 키(`_assembledKey`)와 같으면 같은 차림입니다.
         * @details 여기 빠진 입력은 바뀌어도 낡은 차림이 남는다 — `assemble` 이 읽는 것을 더하면 여기에도 더한다.
         */
        uint64 computeAssemblyKey( const SkeletalMeshComponent& body ) const;
        /** @brief 지난 조립이 세운 것(부품 오브젝트 · 소켓에 붙은 자리 · 몸 유닛의 소켓 작업)이 그대로면 true 입니다. 키가 같을 때만 묻는다. */
        bool isAssemblyIntact( const GameObjectManager& manager, const SkeletalMeshComponent& body ) const;
        /** @brief 몸 부품을 이 오브젝트의 유닛에 입힙니다. 몸 부품 번호를 반환하고, 없으면 -1 입니다. */
        int32 applyBodyPart( GameObjectManager& manager, SkeletalMeshComponent& body );
        /** @brief 체형 축을 풀고(`BodyShape::evaluate`) 굽 높이를 캡슐에 걸고, 본 비율이 있을 때만 비율 단계 작업을 등록합니다. 몸의 포즈를 다시 만들게 표시합니다. */
        void applyBodyShapes( SkeletalMeshComponent& body );
        /**
         * @brief 부품 오브젝트를 해석 결과와 맞춥니다. 같은 것은 그대로 두고, 없어진 것은 지우고(그리던 스킨드 부품은 `_listOutgoingPart` 로 옮기고), 새로 생긴 것은 스폰합니다.
         * @param listDetachEvent 이번 해석에서 떨어져 나간 부품입니다. 없어진 것 가운데 여기 있는 소켓 부품은 지우지 않고 물리로 뗍니다.
         * @return 스폰하지 못한 부품이 있으면 false 입니다.
         */
        [[nodiscard]] bool syncParts( GameObjectManager& manager, SkeletalMeshComponent& body, int32 bodyPart, const vector<AppearanceDetachEvent>& listDetachEvent );
        /** @brief 스킨드 부품 오브젝트를 만들어 몸에 잇고 돌려줍니다(`syncParts` 의 일부). @p pBodyScene 이 없으면 붙이지 않습니다. 만든 구간 컴포넌트는 @p outListSection 에 담습니다. */
        GameObject* spawnSkinnedPart( GameObjectManager& manager, SkeletalMeshComponent& body, SceneComponent* pBodyScene, const ResolvedPart& part,
                                      vector<TComponentHandle<MeshSectionComponent>>& outListSection );
        /** @brief 휘지 않는 스킨드 부품(`deforms="false"`)의 단단한 메시 오브젝트를 만들어 돌려줍니다. 소켓 하나를 따른다(`attachSocketParts`). 만든 구간 컴포넌트는 @p outListSection 에 담습니다. */
        GameObject* spawnRigidPart( GameObjectManager& manager, const ResolvedPart& part, vector<TComponentHandle<MeshSectionComponent>>& outListSection );
        /** @brief 스프라이트 부품의 오브젝트(`SpriteComponent` — 클립 · 그리기 순서 `layer`)를 만들어 돌려줍니다. 소켓에 붙인다(`attachSocketParts`). */
        GameObject* spawnSpritePart( GameObjectManager& manager, const ResolvedPart& part );
        /** @brief 다시 조립해도 그대로 둔 부품 @p inoutKept 에 같은 부품 안에서 바뀔 수 있는 것(구간 머티리얼, 스프라이트 그리기 순서)을 맞춥니다. */
        void refreshKeptPart( GameObjectManager& manager, SpawnedPart& inoutKept );
        /**
         * @brief 해석에서 빠진 부품 @p spawned 가 이번에 떨어져 나간 소켓 부품이면 물리로 떼고(`Debris` 면 조각내고) 놓은 부품 목록(`ReleasedPartList`)에 넘깁니다.
         * @return 떨어져 나간 부품이 아니거나 뗄 수 없으면(물리 바디 없음 — 알린다) false 이고, 부르는 쪽이 지웁니다.
         */
        [[nodiscard]] bool releaseDetachedPart( GameObjectManager& manager, GameObject& object, const SpawnedPart& spawned, const vector<AppearanceDetachEvent>& listDetachEvent );
        /** @brief 이번에 떨어져 나간 `Sever` 부품이 덮은 몸 영역을 같은 오브젝트의 `SkeletalDismembermentComponent` 로 자릅니다. 없으면 오류를 남깁니다. */
        void severDetachedRegions( const vector<AppearanceDetachEvent>& listDetachEvent ) const;
        /** @brief 보이는 장비의 움직임을 같은 오브젝트의 애니메이터에 겁니다 — 덮는 셋을 바꾸고, 입은 뒤 새로 낀 것이 있으면 그 끼는 몽타주를 한 번 틉니다. */
        void applyEquipmentMotions();
        /** @brief 끼는 몽타주가 끝났으면 그 전 상태로 돌아갑니다. 다른 동작이 애니메이터를 가져갔으면 되돌리지 않습니다. */
        void updateEquipMontage();
        /**
         * @brief 부품 오브젝트를 이 외형이 세운 파생으로 적습니다(`Component::recordSpawnedChild`). 열쇠는 해석의 부품 차례, 그 뒤에 놓은 부품의 놓은 차례입니다. 합친 부품은 오브젝트가 없어 빠진다.
         * @details 부품 오브젝트와 조립이 붙인 구간 컴포넌트(`Component::setTransient`)는 세이브 · 스냅숏에 실리지 않아 상태를 실을 때 걷지 않는다. 걷고 다시 세우면 찍는 순간
         *          강체 부품(소켓 무기 · 방패)이 새 바디로 바뀌어 리플레이 키의 물리 상태가 옛 바디를 든다. 세운 차례 대신 상태가 정한 열쇠를 주는 까닭은 다시 조립할 때
         *          남긴 부품이 앞에 서서 세운 차례가 조립 이력마다 다르기 때문이다. 복원은 다시 세운 이 컴포넌트를 그 자리에서 시작해 같은 열쇠로 짝짓는다.
         */
        void recordDerivedOrder( GameObjectManager& manager ) const;
        /** @brief 부품을 모두 거둡니다. @p bPool 이면 소켓 부품을 풀에 넣고, 아니면(끝날 때) 모두 지웁니다. */
        void removeParts( bool bPool );
        /** @brief 부품 하나를 거둡니다 — 합친 부품은 구간 컴포넌트를 몸 오브젝트에서 떼고, @p bPool 이고 소켓 부품이면 풀에 넣고, 풀이 거절하거나 아니면 지웁니다. */
        void retirePart( GameObjectManager& manager, const SpawnedPart& spawned, bool bPool ) const;
        /** @brief 물러나는 부품(`_listOutgoingPart`)을 모두 거둡니다. 새 메시를 걸기 직전이나 기다릴 메시가 없을 때 부릅니다. */
        void retireOutgoingParts( GameObjectManager& manager );
        /** @brief 물러나는 부품을 입은 부품 목록으로 되돌립니다. 다시 짝짓거나(`syncParts`) 모두 거두기(`removeParts`) 전에 부릅니다. */
        void reclaimOutgoingParts();
        /** @brief 소켓 부품을 붙을 위치에 부착합니다. */
        void attachSocketParts( GameObjectManager& manager );
        /**
         * @brief 같은 오브젝트의 후처리 리그(`PoseModifierComponent`)에 소켓 에셋을 가진 소켓 부품을 칸 이름의 강체 유닛으로 잇습니다(`linkRigidUnit`).
         *        리그의 `{ "unit": "MainHand", "socket": "SupportHand" }` 가 지금 든 무기의 소켓을 따른다. 이번 조립에 없는 칸은 연결을 풉니다.
         */
        void linkRigUnits( GameObjectManager& manager );
        /** @brief 리그에 이은 칸을 모두 풉니다. */
        void unlinkRigUnits();
        /** @brief 머티리얼 값을 주인의 부품마다 적용합니다. 구간을 적은 값(`ResolvedAppearance::MaterialValue::_section`)은 그 구간을 그리는 메시에만 겁니다. */
        void applyMaterialValues( GameObjectManager& manager, SkeletalMeshComponent& body );
        /** @brief 보임 여부를 몸과 부품에 적용합니다. 숨겼던 부품이 다시 보이면 그 리그 시뮬레이션을 다시 시작합니다(`restartPartDynamics`). */
        void applyVisibility( GameObjectManager& manager );
        /** @brief `applyVisibility` 를 지금(틱 안이면 틱 뒤에) 부릅니다. 매니저가 없으면 하지 않는다(다음 조립이 보임을 적용한다). */
        void requestApplyVisibility();
        /**
         * @brief 자기 리그(스프링 머리카락 · 망토)를 가진 부품의 시뮬레이션을 버려 다음 평가가 지금 포즈(새 바인드 포즈 · 체형)에서 다시 시작하게 합니다.
         * @details 교체 계약: 새 부품은 새 리그라 늘 처음부터 시작한다. 남긴 부품은 그 리그가 붙은 몸이 바뀌면(몸 메시 · 스켈레톤 · 본 비율) 머리 자리가 한 프레임에 옮겨져
         *          입자가 그 거리만큼 뒤처져 튄다 — 언리얼 AnimDynamics `ResetDynamics` · Chaos Cloth `ForceNextUpdateTeleportAndReset`, 유니티 Spring Bone 리셋과 같은 자리다.
         */
        void restartPartDynamics( GameObjectManager& manager, const SpawnedPart& spawned ) const;
        /** @brief 몸의 현재 포즈로 몸 소켓에 붙은 부품의 위치를 고칩니다. 게임 스레드에서 실행합니다. */
        void refreshSocketTransforms( const SkeletalMeshComponent& body );
        /** @brief 몸 유닛에 단계 작업을 등록합니다. 이미 등록했으면 그대로 둡니다. */
        void registerSocketTask( SkeletalMeshComponent& body );
        void unregisterSocketTask();
        /**
         * @brief 몸 유닛 단계 작업 둘(소켓 · 본 비율, `AnimationPhaseTaskTable`)의 훅입니다. 둘 다 할 일이 있다고 알리지 않는다. 몸이 쉬면(재생 없음) 본이 움직이지 않아
         *        소켓도 비율도 그대로다.
         */
        bool isPhaseTaskRequestingFrame() const { return false; }
        /**
         * @brief 소켓 작업의 캡처 훅입니다(워커). 몸 소켓에 붙은 부품이 있으면 마무리 `refreshSocketTransforms` 가 떠 둔 것을 씁니다.
         * @details 붙은 부품이 없으면 게임 스레드가 할 일이 없어 여기서 바로 지난 포즈로 삼는다. 그 캐릭터의 `tryGetSocketWorldTransform` 은 마무리 콜백에서 이번 프레임의 포즈를 읽는다.
         */
        void captureSocketPose( const SkeletalMeshComponent& body );
        /** @brief 몸 유닛의 소켓에 붙은 부품이 하나라도 있으면 true 입니다. */
        bool hasBodySocketPart() const;
        /** @brief 포즈가 바뀌었거나(`SocketPose::isStale`), 몸 메시가 주 컴포넌트와 따로라(몸만 움직여도 부품 자리가 바뀐다) 소켓 자리를 다시 잡아야 하면 true 입니다. */
        bool isSocketPlacementStale( const SkeletalMeshComponent& body ) const;
        /**
         * @brief 마무리(`refreshSocketTransforms`)가 할 일이 있으면 true 입니다(워커, 캡처 뒤 — `AnimationPhaseTaskTable::_finishNeeded`).
         *        몸 소켓에 붙은 부품이 있고 그 자리를 다시 잡아야 할 때(`isSocketPlacementStale`)입니다.
         *        맨손인 캐릭터, 몸 메시가 주 컴포넌트이고 본이 그대로인 캐릭터는 직렬 마무리 순회에서 빠진다.
         */
        bool isSocketRefreshNeeded( const SkeletalMeshComponent& body ) const;
        /** @brief 첫 차림(`isAwaitingFirstOutfit`)이나 합친 메시(`isAwaitingMergedMesh`)를 기다리는 동안 거짓입니다 — 몸 유닛이 그때까지 그리지 않는다. */
        bool isOutfitReady() const { return isAwaitingFirstOutfit() == false && isAwaitingMergedMesh() == false; }
        void onSocketTaskMeshDetached( SkeletalMeshComponent& unit );
        /**
         * @brief 본 비율 작업은 비율이 있을 때만 쓴다(`runProportionPhase` 가 같은 판정으로 건너뛴다). 비율이 없는데 등록돼 있어도 군중 공유를 막지 않는다.
         * @details `Attachment` 단계에 체형 축이 정한 본 비율(`BoneProportion`)을 몸의 애니메이션 포즈 위에 겹친다(가산 층). 애니메이터(`BasePose`)가 포즈를 만든 뒤,
         *          후처리 리그(`PostProcess`)가 돌기 전이라 리그가 비율이 반영된 포즈를 본다. 비율이 있으면 포즈를 쓰는 작업이라(`Writes`) 몸의 군중 포즈 공유가 꺼진다.
         */
        AnimationPoseAccess getProportionPoseAccess() const;
        void                runProportionPhase( AnimationPhase phase, SkeletalMeshComponent& unit, const AnimationFrameContext& context );
        void                onProportionTaskMeshDetached( SkeletalMeshComponent& unit );
        /** @brief 유닛 번호에 해당하는 오브젝트의 핸들입니다. 몸 · 합친 부품이면 이 오브젝트, 모르는 유닛이면 빈 핸들입니다. 부르는 쪽이 제 매니저(읽기 · 쓰기)로 푼다. */
        GameObjectHandle findUnitHandle( uint32 unitIndex ) const;
        /** @brief 이번 조립의 외형 전개입니다. 미리보기 입히기면 선택을, 아니면 프리셋 id 를 펼칩니다. 펼치지 못하면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool expandSpec( const AppearanceDatabase& database, ExpandedAppearance& outSpec ) const;
        /** @brief 외형 데이터가 다시 읽혔습니다(`AppearanceDatabase::registerReloaded`). 다시 조립을 예약합니다. */
        void onAppearanceDataReloaded();
        /**
         * @brief 베이크한 메시에 필요한 원본 메시 · 피팅 표 · 피팅 데이터를 요청합니다(조립 끝). 구울 것이 없고 지난번에도 베이크하지 않았으면 아무것도 하지 않습니다.
         * @details 씬의 에셋 대기 목록(`waitMeshAssembly`)에 걸고, 다 읽히면 틱 뒤에 `runMeshAssemblyStep` 이 짓기를 내고, 다 지으면 유닛에 건다(미리보기 씬도 플레이 · 틱한다 — 이 자리에서 기다리지 않는다).
         */
        void requestMeshAssembly( GameObjectManager& manager );
        /**
         * @brief 베이크한 메시의 재료와 짓기를 기다리는 동안 씬 프레임의 도착 단계가 부릅니다(`PrimitiveRegistry::addAssetWaiter`). 다 읽었거나 다 지었으면 다음 걸음을 `AppearanceJobSystem` 의 줄에 세웁니다.
         * @details 대기 목록에 있는 동안 자동화의 "에셋 일 0" 이 이 조립을 센다 — 틱이 따로 기다리면 그 프레임이 캡처 판정에 보이지 않았다.
         */
        static bool waitMeshAssembly( Component& component, GameSeconds deltaTime );
        /** @brief 줄에 선 메시 조립의 걸음을 합니다 — 짓기를 아직 안 냈으면 워커에 내고(`MeshAssembly::startBuild`), 다 지었으면 겁니다(`applyMeshAssembly`). 줄에 선 걸음이 없으면 false 입니다. @p bLimited 는 이번 프레임에 시간 상한이 있는지다. */
        [[nodiscard]] bool runMeshAssemblyStep( GameObjectManager& manager, bool bLimited );
        /** @brief 워커가 지은 메시를 몸과 스킨드 부품 유닛의 스킨 원본으로 겁니다(바꿀 것이 없는 부품은 원본). 틱 밖, 게임 스레드입니다. @p bLimited 이면 표면 올리기는 다음 틱에 맡깁니다. */
        void applyMeshAssembly( GameObjectManager& manager, bool bLimited );
        /**
         * @brief 합치지 않은 부품의 유닛마다 베이크한 사본(없으면 원본)을 스킨 원본으로 겁니다. `applyMeshAssembly` 의 일부입니다.
         * @param bMerged 합친 메시를 이미 몸 유닛에 걸었으면 true — 합친 부품은 건너뜁니다.
         * @return 합치지 않은 부품 가운데 베이크한 사본이 있으면 true 입니다.
         */
        [[nodiscard]] bool applyUnitMeshes( GameObjectManager& manager, SkeletalMeshComponent* pBodyUnit, bool bMerged, const CharacterAppearanceMeshBuild& build );
        /** @brief 틱이 할 일(풀에서 꺼낸 뒤 입히기 · 걸기 대기 · 표면 감쇠 · 피부 층 굽기)이 있으면 true 입니다. */
        bool isTickNeeded() const;
        /** @brief 다시 읽기 판 @p reloadEpoch 에서 더 대조할 것이 없으면 true 입니다. */
        bool isReloadChecked( uint32 reloadEpoch ) const;
        /**
         * @brief 조립에 쓴 에셋이 다시 읽혔으면 다시 조립을 예약합니다(`AppearanceReloadSystem`, 게임 스레드, 틱 밖).
         * @return 대조를 마쳤으면 true 입니다. 걸기를 기다리거나 방금 다시 조립을 건 것은 false 이고, 다음 프레임에 다시 묻습니다.
         */
        [[nodiscard]] bool updateReloadedAssets( uint32 reloadEpoch );
        /** @brief 부품 번호의 스킨드 유닛입니다(몸이면 이 오브젝트의 유닛). 없으면 nullptr 입니다. */
        SkeletalMeshComponent* findSkinnedUnit( GameObjectManager& manager, uint32 partIndex ) const;
        /** @brief 병합이 켜져 있고 이 부품이 몸 메시에 합칠 수 있으면(몸이 아닌 스킨드 부품, 자기 리그 없음, 몸과 같은 스켈레톤) true 입니다. */
        bool isMergedPart( const ResolvedPart& part, int32 partIndex ) const;
        /** @brief 합친 부품이 하나라도 있으면 true 입니다. */
        bool hasMergedParts() const;
        /** @brief 지금 상태로 `isMergedMeshAwaited` 를 묻습니다. */
        bool isAwaitingMergedMesh() const;
        /** @brief 입은 차림 없이 `AppearanceJobSystem` 의 줄에서 첫 조립을 기다리면 true 입니다. */
        bool isAwaitingFirstOutfit() const;
        /** @brief 부품 @p spawned 에 지금 상태로 `isFitAwaited` 를 묻습니다. 물러나는 부품이 있으면 피팅하지 않는 새 스킨드 부품도 기다립니다. */
        bool isAwaitingFit( const SpawnedPart& spawned ) const;
        /**
         * @brief 워커가 합친 메시(@p build 의 `_merged`, 비어 있지 않아야 한다)를 몸 유닛에 걸고 합친 부품의 조각마다 구간 컴포넌트를 둡니다.
         * @return 주인 오브젝트가 없으면 false 입니다(몸 원본만 그려진다).
         */
        [[nodiscard]] bool applyMergedMeshes( GameObjectManager& manager, SkeletalMeshComponent& body, const CharacterAppearanceMeshBuild& build );
        /**
         * @brief 부품 하나가 그리는 메시 컴포넌트마다 `func( MeshComponent&, const hashed_string& source )` 를 부릅니다 — 합친 부품은 조각의 구간 컴포넌트, 아니면 부품 오브젝트의 메시 전부입니다.
         * @details `source` 는 그 메시가 그리는 원본 구간 이름이다(구간을 짚는 머티리얼 값이 견준다). 구간 없이 메시 전체를 그리면 비어 있다.
         */
        template <typename Func>
        void forEachPartMesh( GameObjectManager& manager, const SpawnedPart& spawned, Func&& func ) const;
        /** @brief 표면 상태를 그리는 메시마다 `func( MeshComponent&, uint32 부품 번호 )` 를 부릅니다 — 몸(구간 컴포넌트 포함)과 스킨드 · 합친 부품. 소켓 부품은 뺍니다. */
        template <typename Func>
        void forEachSurfaceMesh( GameObjectManager& manager, Func&& func );
        /** @brief 표면 상태를 지금 채널 파일(`_surfaceChannelsPath`) · 해석의 부품 수와 영역 수 @p fitRegionCount 에 맞춥니다(`BodySurface::rebuild`). */
        void rebuildSurface( uint32 fitRegionCount );
        /** @brief 표면 상태를 부품의 머티리얼에 올립니다(채널 스칼라 · 영역 벡터 · 마스크 텍스처). 상태 번호가 그대로면 @p bForce 가 아닌 한 올리지 않습니다. */
        void applySurface( GameObjectManager& manager, bool bForce );
        /** @brief 해석의 피부 층(과 같은 오브젝트의 몸 동작 컴포넌트가 든 번짐)을 굽고 몸 머티리얼에 겁니다(`SkinLayerBakeBinding` — 층 목록 열쇠가 그대로면 다시 굽지 않는다). */
        void applySkinLayers();

    private:
        PROPERTY( Category = "Appearance", DisplayName = "Preset", Tooltip = "CharacterAppearance preset id (*.characterpresets.xml)" )
        CatalogKey<CharacterAppearanceDef> _presetID{};
        PROPERTY( Category = "Appearance", DisplayName = "Seed", Tooltip = "Seed for the preset's random choices (lists, ranges, colour lists)" )
        int32 _seed{ 0 };
        PROPERTY( Category = "Appearance", DisplayName = "Skin Bake Resolution", Min = 16, Max = 4096,
                  Tooltip = "Side (px) of the per-character skin layer bake (makeup, tattoos, smear) the body material reads instead of its albedo map" )
        uint32 _skinBakeResolution{ 512 };
        PROPERTY( Category = "Appearance", DisplayName = "Surface Channels",
                  Tooltip = "Surface channel table (*.surfacechannels.xml): wetness, dirt, blood, tears... Empty keeps the body surface state off" )
        AssetRef<SurfaceChannelTable> _surfaceChannelsPath;
        PROPERTY( Category = "Appearance", DisplayName = "First Person Hidden Slots",
                  Tooltip = "Part owners (slot or customization parameter, e.g. Head, Hair) hidden from the main view in first person; their shadows stay" )
        vector<hashed_string> _listFirstPersonHiddenSlot{};
        PROPERTY( Category = "Appearance", DisplayName = "View Model Slots",
                  Tooltip = "Part owners (e.g. MainHand) a first person view model draws instead: hidden from the main view and casting no shadow" )
        vector<hashed_string> _listViewModelSlot{};

        Subscription _socketTaskRegistration;     ///< 소켓 작업의 유닛 등록 구독
        Subscription _proportionTaskRegistration; ///< 비율 작업의 유닛 등록 구독
        Subscription _socketBoneRequirement;      ///< 몸 소켓의 부모 본을 몸 유닛 본 LOD 의 핵심 본으로 지키는 구독(장비가 바뀌면 다시 낸다)
        PROPERTY( NoSave )
        BodyShape _bodyShape;
        PROPERTY( NoSave )
        string _dynamicsBodyMesh; ///< 부품 리그가 지난 조립에 붙은 몸 메시(바뀌면 남긴 부품의 시뮬레이션을 다시 시작한다)
        PROPERTY( NoSave )
        vector<BoneProportionEntry> _listDynamicsProportion; ///< 부품 리그가 지난 조립에 붙은 몸의 본 비율
        PROPERTY( NoSave )
        AppearanceSocketRig _rig;
        PROPERTY( NoSave )
        AppearanceSocketSetCache _socketCache;
        PROPERTY( NoSave )
        CharacterAppearanceState _state;      ///< 펼친 프리셋과 해석 결과. 장비 · 데이터 · 입력의 버전으로 다시 해석할지 정한다
        const Equipment*         _pEquipment; ///< 빌린 장비(`setEquipment`). 없으면 프리셋의 장비 구성 그대로
        PROPERTY( NoSave )
        SocketPose _socketPose;
        PROPERTY( NoSave )
        vector<SpawnedPart> _listSpawnedPart;
        PROPERTY( NoSave )
        vector<SpawnedPart> _listOutgoingPart; ///< 벗었지만 새 차림의 메시가 걸릴 때까지 그리는 스킨드 부품. 메시를 기다리는 동안에만 있다
        PROPERTY( CustomSave )
        ReleasedPartList _releasedParts;
        PROPERTY( CustomSave )
        vector<AppearanceSlotItem> _listSlotOverride;
        PROPERTY( NoSave )
        vector<hashed_string> _listHiddenSlot; ///< 보임과 따로 숨기는 슬롯(`setHiddenSlots`)
        PROPERTY( NoSave )
        vector<hashed_string> _listRigUnit; ///< 후처리 리그에 강체 유닛으로 이은 칸(`linkRigUnits`)
        PROPERTY( NoSave )
        vector<AppearanceSlotItem> _listDressedItem; ///< 지난 조립이 낀 아이템 — 여기 없던 것이 새로 낀 것이다(`applyEquipmentMotions`)
        PROPERTY( CustomSave )
        hashed_string _equipMontage; ///< 트는 중인 끼는 몽타주. 비면 없다
        PROPERTY( CustomSave )
        hashed_string _equipResumeState; ///< 끼는 몽타주가 끝나면 돌아갈 애니메이터 상태
        PROPERTY( NoSave )
        vector<hashed_string> _listAppliedMaterialName; ///< 지난 조립이 머티리얼 인스턴스에 건 이름(`applyMaterialValues` 가 지우고 다시 건다)
        PROPERTY( NoSave )
        TComponentHandle<SkeletalMeshComponent> _taskUnit; ///< 단계 작업을 등록한 몸 유닛
        PROPERTY( CustomSave )
        AppearanceSelection       _selection;        ///< 선택 입히기의 선택(`applySelection` · `previewSelection` — `_bSelectionSet` 일 때만 쓴다)
        const AppearanceDatabase* _pPreviewDatabase; ///< 미리보기 입히기의 데이터(빌린 것). 있으면 게임 서비스를 보지 않고 구운 메시 캐시를 건너뛴다
        PROPERTY( CustomSave )
        DeferredStateRestore _restore;                 ///< 시작 전에 받은 세이브 상태
        Subscription         _reloadSubscription;      ///< 외형 데이터 다시 읽기의 구독(플레이 중에만). 데이터 서비스가 먼저 사라지면 무효가 된다
        Subscription         _firstPersonSubscription; ///< 오브젝트의 1인칭 전환 사건(등록 중에만)
        PROPERTY( NoSave )
        MeshAssembly _meshAssembly;
        PROPERTY( NoSave )
        uint32 _assembleCount;
        PROPERTY( NoSave )
        uint32 _checkedReloadEpoch; ///< 낡지 않다고 확인한 다시 읽기 판 — 판이 그대로면 대조하지 않는다
        PROPERTY( NoSave )
        int32 _bodyPart;
        PROPERTY( NoSave )
        uint8 _bPartsVisible : 1;
        PROPERTY( Category = "Appearance", DisplayName = "Merge Parts",
                  Tooltip = "Merge the body and the skinned parts that follow it into one sectioned mesh: one skinning unit and one pose, each part still drawn with its own material" )
        uint8 _bMergeParts : 1;
        PROPERTY( NoSave )
        uint8 _bAssembleScheduled : 1; ///< 조립을 예약했고 아직 하지 않았다(줄에 서 있는 동안도)
        PROPERTY( NoSave )
        uint8 _bStarted : 1;
        PROPERTY( NoSave )
        uint8 _bProportionTask : 1; ///< 본 비율 단계 작업을 몸 유닛에 등록했다(비율이 있을 때만 등록해 군중 공유를 막지 않는다)
        PROPERTY( NoSave )
        uint8 _bPartsStripped : 1; ///< 풀 반환이 부품을 걷었다 — 다음 조립까지 다시 켜진 틱이 입힌다
        PROPERTY( CustomSave )
        uint8 _bSelectionSet : 1; ///< 프리셋 id 대신 `_selection` 으로 입힌다(`applySelection` · `previewSelection`, `setPreset` 이 푼다)
        PROPERTY( NoSave )
        uint8 _bSeenInFirstPerson : 1; ///< `handleFirstPersonViewChanged`
        PROPERTY( NoSave )
        uint8 _bJobQueued : 1; ///< `AppearanceJobSystem` 의 줄에 서 있다(하나만 선다)
        PROPERTY( NoSave )
        AppearanceAssembleSplit _assembleSplit; ///< 예약된 조립을 나눠 하는 자리(`assemble`)
        PROPERTY( NoSave )
        vector<TComponentHandle<MeshSectionComponent>> _listBodySection; ///< 몸 부품의 `<Section>` 중 둘째부터를 그리는 구간 컴포넌트(몸 오브젝트에 붙는다 — `applyBodyPart`)
        PROPERTY( NoSave )
        BodySurface _surface;
        PROPERTY( NoSave )
        SkinLayerBakeBinding _skinBake; ///< 피부 층 굽기와 몸 머티리얼 걸기(번짐 텍스처 · 결과 핸들을 쥔다)
        PROPERTY( NoSave )
        optional<uint64> _assembledKey; ///< 마지막으로 끝낸 조립의 키(`computeAssemblyKey`). 산출물을 거뒀거나 스폰하지 못한 부품이 있으면 비어 다음 조립이 다시 한다
    };
} // namespace sw
