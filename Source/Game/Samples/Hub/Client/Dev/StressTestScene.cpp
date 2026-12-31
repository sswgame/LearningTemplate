#include "pch.h"

#include "Game/Samples/Hub/Client/Dev/StressTestScene.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/StructRows.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Animation/Component/FacialAnimationComponent.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Content/GlobalAssetPath.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Rendering/Visual/Component/DirectionalLightComponent.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/Component/PointLightComponent.h"
#include "Engine/Rendering/Visual/Component/SpotLightComponent.h"
#include "Engine/Rendering/Visual/MeshInstanceBatch.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/UI/Layout/BoxPanel.h"
#include "Engine/UI/Layout/WidgetLayoutSlot.h"
#include "Engine/UI/Widget/SliderWidget.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/World/WidgetComponent.h"
#include "Engine/World/Character/Hit/RagdollComponent.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Character/Socket/SocketSet.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/MaterialTintCache.h"
#include "Game/Samples/Hub/Client/Dev/StressTestCombatComponent.h"
#include "Game/Samples/Hub/Client/Dev/StressTestMoverComponent.h"
#include "Game/Samples/Hub/Client/Dev/StressTestSceneSettings.h"

namespace sw
{
    namespace
    {
        /** @brief 스트레스가 보관할 머티리얼 인스턴스 상한입니다. 넘으면 새로 붙이는 대신 제거합니다. */
        constexpr size_t kChurnInstanceCap = 512;
        /** @brief 래그돌 군중이 쓰러진 수를 로그로 남기는 프레임 간격입니다. 소수로 정했으므로 `-gv_stressTestRagdollPeriod` 의 배수와 겹치지 않아, 같은 상태만 기록되는 일이 없습니다. */
        constexpr uint32 kRagdollLogInterval = 97;
        /**
         * @brief 벤치가 섞어 쓸 도형입니다. `PrimitiveMeshBuilder::createPrimitive` 가 아는 이름입니다.
         * @note 큐브가 첫 번째여야 합니다. `-gv_stressTestMeshShapes=1`(기본값)일 때 큐브만 그려야
         *       기존 측정과 스크린샷을 비교할 수 있습니다.
         */
        constexpr string_view kArrBenchShape[] = { MeshAssetFormat::kBuiltinCube, MeshAssetFormat::kBuiltinSphere, MeshAssetFormat::kBuiltinCylinder, MeshAssetFormat::kBuiltinCapsule,
                                                   MeshAssetFormat::kBuiltinCone };

        struct StressTestSceneInternal
        {
            static constexpr uint32  kGlassTintStride     = 977u; ///< 유리 틴트를 슬롯마다 다른 색 번호로 벌리는 소수 걸음과 시작
            static constexpr uint32  kGlassTintOffset     = 13u;
            static constexpr float32 kFitFallbackScale    = 3.0f; ///< 시야각이 0 에 가까울 때 쓰는 거리(반 크기 대비)
            static constexpr float32 kFarPlaneMargin      = 3.0f; ///< 원 평면을 장면 뒤로 넉넉히 민다
            static constexpr uint32  kMarkerNumberBase    = 100u; ///< 표지의 수는 세 자리(100 ~ 999)다
            static constexpr uint32  kMarkerNumberSpan    = 900u;
            static constexpr float32 kBenchColorFloor     = 0.35f; ///< 벤치 색의 어두운 끝과 폭 — 너무 어두우면 조명을 확인하기 어렵다
            static constexpr float32 kBenchColorSpan      = 0.65f;
            static constexpr uint32  kHashPrimeA          = 2246822519u; ///< 번호를 흩는 곱수(xxHash 의 32 비트 소수)
            static constexpr uint32  kHashPrimeB          = 3266489917u;
            static constexpr uint32  kScatterAxisMask     = 0x3FFu; ///< 해시의 10 비트씩을 축 하나의 자리로 쓴다
            static constexpr float32 kScatterAxisMax      = 1023.0f;
            static constexpr float32 kScatterColorFloor   = 0.3f;
            static constexpr float32 kScatterColorSpan    = 0.7f;
            static constexpr float32 kGlassAlphaFloor     = 0.25f; ///< 다시 굴린 유리 알파의 범위
            static constexpr float32 kGlassAlphaSpan      = 0.35f;
            static constexpr float32 kByteMax             = 255.0f;
            static constexpr float32 kHealthFloor         = 0.2f; ///< 이름표 체력 막대의 범위와 단계 수
            static constexpr float32 kHealthSpan          = 0.8f;
            static constexpr uint32  kHealthStepCount     = 10u;
            static constexpr uint32  kIndexHashMultiplier = 2654435761u; ///< 크누스 곱셈 해시(2^32 / 황금비) — 인덱스를 결정적으로 흩는다
            static constexpr uint32  kHashHalfBits        = 16u;         ///< 32 비트 해시를 두 축에 나누는 비트 수
            static constexpr uint32  kHashHalfMask        = 0xFFFFu;     ///< 해시 아래 절반
            static constexpr float32 kHashHalfMax         = 65535.0f;    ///< 해시 절반의 최댓값(0..1 로 나눈다)

            /** @brief 맞춤이 옮기는 카메라들입니다. 캡처 카메라(`spawnBenchViews`)는 자기 자리와 출력이 있어 뺀다(카메라를 옮기는 곳은 맞춤 한 곳이다). */
            static vector<CameraComponent*> collectFramedCameras( GameObjectManager& objects )
            {
                vector<CameraComponent*> listCamera;
                for ( CameraComponent* pCamera : objects.getCameraRegistry().getAll() )
                {
                    if ( pCamera != nullptr && pCamera->getRole() != CameraRole::Capture )
                        listCamera.push_back( pCamera );
                }
                return listCamera;
            }

            /** @brief @p value 의 백분위 자리(100 으로 나눈 나머지)가 @p percent 아래인지입니다 — 번호의 그 비율만 고른다. */
            static bool isWithinPercent( uint32 value, uint32 percent )
            {
                const uint32 slot = value % constant::ratio::kPercent<uint32>;
                return slot < percent;
            }

            /** @brief 시야각 @p fovY 의 카메라가 반지름 @p radius 를 화면 높이에 담는 거리입니다. 시야각이 0 에 가까우면 @p fallbackDistance 입니다. */
            static float32 computeFitDistance( float32 fovY, float32 radius, float32 fallbackDistance )
            {
                const float32 tanHalf = MathUtil::tan( fovY * 0.5f );
                return tanHalf > MathUtil::kEpsilon ? radius / tanHalf : fallbackDistance;
            }

            /**
             * @brief 망토 메시를 망토 스켈레톤(`knight_cape.skeleton.xml` — 루트 + 아래로 사슬)에 높이로 나눠 묶은 스킨드 사본을 만듭니다.
             * @details 원본 망토(KayKit)는 스킨이 없는 단단한 부품이다 — 스프링 본을 보이려고 데모가 뼈 데이터를 두고 가중치를 높이로 나눈다
             *          (실제 게임은 DCC 에서 스킨한 망토). 정점 높이가 사슬 본 두 개 사이면 둘에 선형으로 나눈다.
             */
            static shared_ptr<Mesh> createCapeSkinnedCopy( const Mesh& source, const Skeleton& skeleton )
            {
                const vector<float4x4>&   listModel  = skeleton.getReferenceModel();
                const uint32              boneCount  = skeleton.getBoneCount();
                const vector<MeshVertex>& listVertex = source.getCPUView().getVertices();
                vector<MeshSkinVertex>    listSkin( listVertex.size() );
                for ( size_t index = 0; index < listVertex.size() && boneCount >= 2; ++index )
                {
                    const float32 y     = listVertex[index]._arrPosition[1];
                    uint32        lower = 0;
                    while ( lower + 2 < boneCount && y < listModel[lower + 1].getTranslation()._y )
                    {
                        ++lower;
                    }
                    const float32   top      = listModel[lower].getTranslation()._y;
                    const float32   bottom   = listModel[lower + 1].getTranslation()._y;
                    const float32   fraction = MathUtil::saturate( ( top - y ) / MathUtil::max( top - bottom, MathUtil::kLooseEpsilon ) );
                    MeshSkinVertex& skin     = listSkin[index];
                    skin._arrJoint[0]        = static_cast<uint16>( lower );
                    skin._arrJoint[1]        = static_cast<uint16>( lower + 1 );
                    skin._arrWeight[0]       = 1.0f - fraction;
                    skin._arrWeight[1]       = fraction;
                }
                shared_ptr<Mesh> copy = Mesh::create( MeshCPUAccess::Keep );
                (void)copy->setGeometryWithTangents( vector<MeshVertex>( listVertex ), vector<uint32>( source.getIndices() ) ); // 원본에서 이미 검사한 정점 · 인덱스다
                // 정점이 스켈레톤 레퍼런스 포즈 자리에 있다 — 그 포즈가 이 메시의 바인드다.
                MeshSkinBinding skinBinding{};
                skeleton.computeReferenceInverseBinds( skinBinding._listInverseBind );
                skinBinding._layoutHash = skeleton.getHierarchyHash( boneCount );
                if ( copy->setSkin( std::move( listSkin ), std::move( skinBinding ) ) == false )
                    copy = nullptr;
                return copy;
            }

            /** @brief 오브젝트에 유닛(스켈레탈 메시)을 붙이고 메시 id 와 머티리얼(KayKit 아틀라스)을 풉니다. */
            static SkeletalMeshComponent* addUnit( GameObject& object, const string& meshID, const string& materialPath )
            {
                SkeletalMeshComponent* pUnit = object.addComponent<SkeletalMeshComponent>();
                if ( pUnit == nullptr )
                    return nullptr;
                pUnit->setMeshID( meshID );
                pUnit->setMaterialPath( materialPath );
                pUnit->resolveRenderAssets();
                return pUnit;
            }
            static constexpr uint32 kHangulFirst = 0xAC00u; ///< '가'
            static constexpr uint32 kHangulCount = 11172u;  ///< 현대 한글 음절 수(U+AC00..U+D7A3)
            /// 음절을 고르는 보폭이다. 음절 수와 서로소라 N 개가 모두 다르고, 받침 · 모음이 고루 섞인다.
            static constexpr uint32 kHangulStride = 37u;
            /// 몇 음절마다 띄어 쓸지다. 줄 바꿈이 단어 경계에서 일어나게 한다.
            static constexpr uint32 kHangulWordLength = 6u;

            static void setFixedSize( Widget& widget, float32 width, float32 height )
            {
                WidgetLayoutSlot slot = widget.getLayoutSlot();
                slot._widthOverride   = width;
                slot._heightOverride  = height;
                widget.setLayoutSlot( slot );
            }

            /** @brief 서로 다른 한글 음절 @p count 개로 된 글입니다(같은 실행이면 늘 같은 글). */
            static string makeHangulText( uint32 count )
            {
                string text;
                text.reserve( static_cast<size_t>( count ) * 4u );
                for ( uint32 index = 0; index < count; ++index )
                {
                    if ( index > 0 && ( index % kHangulWordLength ) == 0 )
                        text.push_back( ' ' );
                    StringUtil::appendUTF8( text, kHangulFirst + ( index * kHangulStride ) % kHangulCount );
                }
                return text;
            }
        };

        [[nodiscard]] bool loadBenchSceneSettings( const AssetID& id, StressTestSceneSettings& outSettings )
        {
            return ReflectedXMLFile::loadDesc( id, outSettings );
        }
    } // namespace

    // ------------------------------------------------------------------------------
    // 벤치 스위치(`-gv_stressTest*`). 이 파일만 읽으므로 여기서 정의한다.
    // ------------------------------------------------------------------------------
    /**
     * @brief `-gv_stressTestMeshes=N`: 시작할 때 만들 벤치 큐브 수입니다. 0 이면 만들지 않습니다.
     * @details 이 값이 0 이 아니면 `HubGame` 은 `GameConfig` 의 시작 씬 대신 벤치 씬을 만듭니다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestMeshes, 0, "시작 시 생성할 벤치 큐브 수 (0=사용 안 함)" );

    /**
     * @brief `-gv_stressTestCharacters=N`: 스킨드 캐릭터(KayKit 기사) N 명을 한 줄로 스폰하고, 짝수 번째는 Idle, 홀수 번째는 Walking_A 를 재생합니다.
     * @details GPU 스키닝(모프 풀의 스킨 구간, mesh_skin.hlsl)과 애니메이션 시스템을 실제 에셋으로 실행하는 스위치입니다. `-gv_screenshotFrame` 을 둘
     *          다르게 주고 찍으면 포즈가 달라야 합니다. 개발 빌드 전용입니다. 에셋은 공용 팩(common)에 있습니다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestCharacters, 0, "벤치 스킨드 캐릭터 수 (0=사용 안 함, KayKit 기사 · Idle/Walking_A)" );

    /**
     * @brief `-gv_stressTestCharacterColumns=N`: 벤치 캐릭터를 한 줄이 아니라 N 열 격자로 배치합니다(0 이면 한 줄). 천 명을 한 줄로 세우면 길이가 1.6km 가 됩니다.
     * @details 카메라는 격자의 앞 위쪽에서 내려다봅니다. 앞줄은 크고 뒷줄은 작아서 애니메이션 LOD 의 단계가 고르게 나옵니다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestCharacterColumns, 0, "벤치 캐릭터를 N 열 격자로 세운다 (0=한 줄)" );

    /**
     * @brief `-gv_stressTestCharacterPrefab=<guid:… 나 에셋 경로>`: 벤치 캐릭터를 KayKit 기사 대신 이 프리팹으로 스폰합니다(예: 외형 · 병합을 쓰는 `common/prefabs/quaternius/bodies/townsfolk_merged.prefab.xml`).
     * @details 프리팹의 애니메이터 · 외형이 스스로 움직이고 차려입으므로 짝수 · 홀수 클립, 시작 시각 흩기, 부품 · 무기 유닛 스위치는 기사에만 걸린다. 위치 · 방향 · 격자는 같다.
     */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalAssetPath, gv_stressTestCharacterPrefab, "", "벤치 캐릭터 프리팹 (guid: 참조나 에셋 경로, 비우면 KayKit 기사)" );

    /**
     * @brief `-gv_stressTestCrowdShare=1`: 벤치 캐릭터의 군중 포즈 공유를 켭니다(`SkeletalMeshComponent::setShareCrowdPose`).
     * @details 끄면(기본값) 캐릭터마다 스킨 사본, 포즈, 팔레트를 따로 씁니다. 켜면 같은 상태와 위상의 캐릭터끼리 포즈 하나와 결과 구간 하나를 나눠 쓰고, 아주 먼 캐릭터는 VAT 로 그립니다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestCrowdShare, 0, "벤치 캐릭터 군중 포즈 공유 (0=캐릭터마다 사본 · 1=그룹 공유 + 먼 캐릭터 VAT)" );

    /**
     * @brief `-gv_stressTestCharacterStagger=1`: 벤치 캐릭터의 시작 시각을 인덱스 해시로 흩어 놓습니다(군중이 한 프레임에 맞춰 움직이지 않게 합니다).
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestCharacterStagger, 0, "벤치 캐릭터 시작 시각을 흩는다 (0=모두 0 초)" );

    /**
     * @brief `-gv_stressTestCharacterBlend=1`: 프리팹 벤치 캐릭터마다 2D 블렌드 스페이스의 두 파라미터를 인덱스 해시로 범위 안에 흩어 놓습니다.
     * @details 파라미터 이름 · 범위는 벤치 데이터(`_characterBlendParameterX` · `Y` · `_characterBlendMinimum` · `Maximum`)다. 표본 위에만 서지 않게 해 삼각형 셋을 섞는 비용을 잰다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestCharacterBlend, 0, "프리팹 벤치 캐릭터의 2D 블렌드 파라미터를 흩는다 (0=그대로)" );

    /**
     * @brief `-gv_stressTestCharacterFollowers=K`: 벤치 캐릭터(몸)마다 리더 포즈로 몸을 따르는 부품 유닛 K 개를 더합니다(모듈 캐릭터의 옷 · 머리 모양).
     * @details 애니메이션 시스템의 의존 레벨(몸 = 레벨 0, 부품 = 레벨 1)과 연결 성분(캐릭터마다 K+1 개)을 재는 스위치입니다. 부품은 메시가 없고 몸과 같은 스켈레톤만 가져
     *          평가 비용만 더합니다. 대조군은 같은 총 유닛 수를 독립 캐릭터로 채웁니다(`-gv_stressTestCharacters` = N × (1 + K), 부품 없음).
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestCharacterFollowers, 0, "벤치 캐릭터마다 리더 포즈 부품 유닛 수 (0=없음, 의존 레벨 · 성분 측정)", 0, MathUtil::kMaxInt32 );

    /**
     * @brief `-gv_stressTestCharacterWeapon=1`: 벤치 캐릭터마다 후처리 리그(`knight_weapon.rig.xml`)가 달린 무기 유닛을 더합니다.
     * @details 무기의 리그 대상은 가장 깊은 부품(`-gv_stressTestCharacterFollowers` 가 0 이면 몸)이라, 부품이 있으면 레벨이 셋(몸 → 부품 → 무기)이 됩니다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestCharacterWeapon, 0, "벤치 캐릭터마다 리그 무기 유닛 (0=없음, 가장 깊은 부품이 대상이라 레벨이 하나 깊어진다)" );

    /**
     * @brief `-gv_stressTestFaces=N`: 테스트 머리 N 개를 한 줄로 스폰합니다(얼굴 애니메이션 확인용). 모두 카메라를 바라보고(시선) 눈을 깜빡입니다.
     *        짝수 번째는 Talk 클립(모프 가중치 커브)을 재생하면서 Happy 표정을 0.6 으로 짓고, 홀수 번째는 테스트 음성을 말합니다(비즘 트랙).
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestFaces, 0, "벤치 테스트 머리 수 (0=사용 안 함, 모프 · 표정 · 립싱크 · 깜빡임 · 시선)" );

    /**
     * @brief `-gv_stressTestCombat=1`: KayKit 스켈레톤 적이 걸으며(발소리 알림, 바닥 재질) 무기 레이캐스트를 맞고(히트 존, 움찔), 180 프레임에 치명적인 피격으로 래그돌이 되고
     *        오른손 소켓의 칼이 물리로 떨어진 뒤 900 프레임에 일어납니다(`StressTestCombatComponent`). 로그 `[StressTestCombat]` 이 피격, 발소리, 래그돌 상태를 기록합니다.
     * @details 개발 빌드 전용입니다. 에셋은 공용 팩(common)에 있습니다(`gv_stressTestCharacters` 와 같습니다).
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestCombat, 0, "벤치 전투 연출 (0=사용 안 함, KayKit 스켈레톤 — 알림 · 히트 존 · 래그돌 · 칼 떨어뜨리기)" );

    /**
     * @brief `-gv_stressTestRagdolls=N`: 래그돌을 가진 KayKit 스켈레톤 N 명을 격자로 스폰하고, 프레임마다 일부를 쓰러뜨리거나 일으켜서 틱 멤버십과 애니메이션 유닛의 활성 상태가 계속 바뀌게 합니다.
     * @details 개발 빌드 전용입니다. IK 부하를 보려면 `-gv_stressTestRig=M` 을 함께 줍니다(기사들이 같은 씬에 섭니다). 캐릭터 한 명은 `-gv_stressTestRagdollPeriod` 프레임마다 한 번 상태가 바뀝니다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestRagdolls, 0, "벤치 래그돌 군중 수 (0=사용 안 함, KayKit 스켈레톤 — 쓰러지고 일어나기를 반복)" );

    /** @brief `-gv_stressTestRagdollPeriod=P`: 군중의 각 캐릭터가 P 프레임마다 서 있으면 쓰러지고 쓰러져 있으면 일어납니다(시작 프레임은 인덱스로 흩어 놓습니다). */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestRagdollPeriod, 60, "래그돌 군중이 상태를 바꾸는 주기 (프레임)", 1, MathUtil::kMaxInt32 );

    /**
     * @brief `-gv_stressTestMaterialInstances=1`: 벤치 큐브마다 개별 MaterialInstance 를 줍니다.
     * @details 배치 키가 인스턴스 포인터를 포함하므로 배치가 1개에서 N개로 갈라집니다. 배치와 드로우
     *          경로에 실제 부하를 거는 유일한 방법입니다.
     * @note 기본은 꺼 둡니다. 배치가 하나인 기본 측정과 부하 형태가 다르기 때문입니다. 프레임마다 구조 버퍼 업로드가
     *       여러 번 실행되는 경로여서 DX12 업로드 얼로케이터의 펜스 구간 처리(`updateBuffer`)를 테스트하기에 좋습니다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestMaterialInstances, 0, "벤치 큐브마다 MaterialInstance 부여 (배치를 큐브 수만큼 가른다)" );

    /**
     * @brief `-gv_stressTestMaterialTextures=1`: 큐브마다 준 머티리얼 인스턴스(`-gv_stressTestMaterialInstances=1`)가 색 대신 알베도 맵만 바꿉니다(설정 `_listBenchTexture` 를 돌려 쓴다).
     * @details 셰이더 · 파라미터 값이 같고 텍스처만 다른 머티리얼의 병합 측정 장면이다. 네이티브 bindless(DX12 · Vulkan)는 이런 배치를 멀티 드로우 하나로 묶고,
     *          에뮬(DX11 · GL · WebGPU)은 텍스처 칸이 달라 따로 그린다 — `RT.Draw.indirectCalls` 로 견준다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestMaterialTextures, 0, "큐브별 머티리얼 인스턴스가 알베도 맵만 바꾼다 (0=색을 바꾼다)" );

    /**
     * @brief `-gv_stressTestMeshVariants=N`: 벤치가 쓸 메시 종류 수입니다. 배치 키에 메시가 들어가므로 곧 배치 수입니다.
     * @details 기본값 1 에서는 모든 큐브가 한 배치로 합쳐져서 드로우 경로(드로우별 상수와 바인딩)를 전혀 측정하지 못합니다.
     *          실제 씬은 늘 여러 메시를 쓰므로, 드로우 경로를 측정하거나 다중 배치 버그를 찾으려면 이 값을 올립니다.
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestMeshVariants, 1, "벤치 메시 종류 수 (= 배치 수, 드로우 경로 측정용)", 1, MathUtil::kMaxInt32 );

    /**
     * @brief `-gv_stressTestTransparent=<퍼센트>`: 벤치 큐브 중 이 비율을 투명으로 만듭니다(0 이면 전부 불투명).
     * @details 투명 오브젝트는 불투명 오브젝트와 다른 경로를 탑니다. 배치가 깊이 순서로 나뉘고, 컬링이 압축한 순서를
     *          instance_sort 가 되돌리며, 블렌딩 PSO 를 씁니다. 벤치가 전부 불투명이면 그 경로를 한 번도
     *          실행하지 않습니다. 투명 큐브는 소수의 머티리얼 인스턴스를 나눠 쓰므로 한 배치에 투명
     *          인스턴스가 여럿 들어갑니다. 그래야 배치 안의 정렬이 실제로 검사됩니다.
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestTransparent, 25, "벤치 큐브 중 투명으로 만들 비율 (퍼센트)", 0, 100 );

    /**
     * @brief `-gv_stressTestMaterialChurn=N`: 매 프레임 머티리얼 인스턴스 N 개의 값을 무작위로 바꿉니다.
     * @details 색과 러프니스를 흔듭니다. 정적인 벤치는 머티리얼 바이트가 한 번 업로드된 뒤 영원히 그대로여서
     *          "바뀐 것만 업로드하는" 경로(`GPUScene::MaterialGroupBuffers::GroupBuffer::_lastBytes` 비교, 인스턴스 CB 재작성,
     *          구조 버퍼 재업로드)를 한 번도 실행하지 않습니다. 이 스위치가 그 경로를 매 프레임 실행합니다.
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestMaterialChurn, 0, "프레임당 값을 무작위로 바꿀 머티리얼 인스턴스 수 (0=사용 안 함)", 0, MathUtil::kMaxInt32 );

    /**
     * @brief `-gv_stressTestMaterialChurnAdd=N`: 매 프레임 인스턴스 N 개를 새로 붙이거나 제거합니다.
     * @details 값이 아니라 집합을 흔듭니다. 붙이면 배치 키가 갈리고 머티리얼 요소 테이블에 슬롯이 하나
     *          늘어납니다. 제거하면 참조가 사라져서 `freeUnusedMaterialElements` 가 그 슬롯을 회수하고 다음에
     *          재사용합니다. 슬롯을 옮기지는 않으므로 인스턴스에 적힌 materialIndex 는 그대로여야 합니다.
     *          제거한 인스턴스는 렌더 패킷이 아직 참조하고 있을 수 있습니다. 그래서 소유권이 마지막 참조와 함께
     *          실제로 사라지는지(상수 버퍼 해제 포함)도 함께 검사합니다.
     * @note 인스턴스 수는 512개에서 멈춘다. 그 뒤로는 새로 붙이는 대신 제거하는 쪽으로 기운다.
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestMaterialChurnAdd, 0, "프레임당 새로 붙이거나 떼어낼 머티리얼 인스턴스 수 (0=사용 안 함)", 0, MathUtil::kMaxInt32 );

    /**
     * @brief `-gv_stressTestMaterialChurnKeyword=N`: N 프레임마다 인스턴스 하나의 런타임 스위치를 바꿉니다. 큐브는 스위치를 선언한 머티리얼(`_permutationMaterial`)을 씁니다.
     * @warning 셰이더가 다시 컴파일됩니다. 퍼뮤테이션 해시가 바뀌면 배치 키가 갈리고 PSO 가 새로
     *          만들어지므로 프레임 시간이 크게 튑니다. 성능 측정용이 아니라 퍼뮤테이션 경로가 살아 있는지
     *          확인하는 스위치입니다. 값은 크게 줍니다(예: 60 은 1초에 한 번).
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestMaterialChurnKeyword, 0, "N 프레임마다 런타임 스위치를 흔듭니다 (0=사용 안 함)", 0, MathUtil::kMaxInt32 );

    /**
     * @brief `-gv_stressTestMaterialChurnSwap=N`: 매 프레임 큐브 N 개의 머티리얼 인스턴스를 이미 있는 다른 인스턴스로 바꿉니다(메시 컴포넌트의 머티리얼 교체).
     * @details 값도 집합도 그대로이고 큐브가 드는 배치만 바뀐다 — 장면 빌더가 그 칸만 옛 배치에서 빼 새 배치에 넣는지(`GT.GPUScene.build.patchEnter` · `patchLeave`),
     *          다시 나누기(`GT.GPUScene.build.partition`)로 가지 않는지 잰다. 같은 부모의 인스턴스로만 바꾼다(블렌드가 뒤집히지 않게).
     *          `-gv_stressTestMaterialInstances=1` 과 함께 쓴다(돌려 쓸 인스턴스가 큐브 수만큼 있다).
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestMaterialChurnSwap, 0, "프레임당 머티리얼 인스턴스를 다른 기존 인스턴스로 바꿀 큐브 수 (0=사용 안 함)", 0, MathUtil::kMaxInt32 );

    /**
     * @brief `-gv_stressTestMeshShapes=N`: 벤치가 섞어 쓸 도형 수입니다(1 은 큐브만, 최대 5).
     * @details 순서는 큐브, 구, 실린더, 캡슐, 원뿔입니다. 큐브 하나만 쓰면 삼각형이 12개뿐이고 면이
     *          축에 정렬되어 있어서 래스터화, 보간, 컬링을 거의 자극하지 못합니다. 곡면을 섞으면 배치마다
     *          정점 수가 크게 달라져서 간접 인자, 정점 버퍼 바인딩, 바운드 반경이 전부 다른 값을 씁니다.
     * @note 기본값이 1 인 이유는 기존 측정과 스크린샷을 그대로 유지하기 위해서입니다. 도형을 섞으면 이미지가
     *       달라지므로 큐브만 쓴 측정값과 직접 비교할 수 없습니다.
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestMeshShapes, 1, "벤치가 섞어 쓸 도형 수 (1=큐브만 · 최대 5: 큐브·구·실린더·캡슐·원뿔)", 1, static_cast<int32>( SW_COUNT_OF( kArrBenchShape ) ) );

    /**
     * @brief `-gv_stressTestScanProps=1`: 메시 벤치가 원시 도형 대신 스캔 소품(설정 `_listScanProp` — Poly Haven, 수천 ~ 6 만 삼각형 · 2k PBR 텍스처)을 그립니다.
     * @details 원시 도형은 삼각형이 수십 개에 텍스처가 없어 실제 게임의 정점 · 텍스처 대역폭 · 노멀맵 셰이딩 부하를 재지 못한다. 종류 수 = 소품 수이고
     *          (`-gv_stressTestMeshVariants` · `-gv_stressTestMeshShapes` 는 무시), 종류마다 자기 머티리얼이라 배치도 소품 수다.
     * @note 기본값 0 은 원시 도형 측정 · 스크린샷을 그대로 둔다. GPU 모프는 원시 도형에만 건다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestScanProps, 0, "메시 벤치가 원시 도형 대신 스캔 소품을 그립니다 (0=원시 도형)" );

    /**
     * @brief `-gv_stressTestMeshMorph=1`: 벤치 도형의 정점을 GPU 가 매 프레임 변형합니다.
     * @details 컴퓨트(mesh_morph.hlsl)가 레스트 포즈를 읽어 결과 버퍼에 쓰고, 정점 셰이더가 그 결과를
     *          `SV_VertexID` 로 읽습니다. CPU 는 정점을 한 번도 다시 업로드하지 않습니다. `Mesh::setVertices` 로
     *          매 프레임 바꾸면 메시마다 정점 버퍼를 파괴하고 다시 만들어야 하고, 게임 스레드에서 부르는 호출이라
     *          OpenGL 에서는 컨텍스트도 없습니다.
     * @note 기본값이 0 인 이유는 픽셀 비교 검증을 흔들지 않기 위해서입니다. 켠 상태의 검증은
     *       `-gv_screenshotFrame` 으로 서로 다른 시각을 찍어 이미지가 실제로 달라지는지로 확인합니다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestMeshMorph, 0, "벤치 도형의 정점을 GPU 가 매 프레임 변형합니다 (0=사용 안 함)" );

    /**
     * @brief `-gv_stressTestAnimate=0`: 벤치의 모든 시간 구동 변화를 멈춥니다(기본값 1 은 움직입니다).
     * @details 기하가 있는 씬을 픽셀로 비교하려면 이 스위치가 필요합니다. 벤치는 두 가지를 시간에 따라
     *          움직입니다. 컴퓨트(instance_animation)가 만드는 회전과, `update()` 의 사인파가 만드는 상하
     *          이동과 스케일입니다. 둘 다 실제 시계의 델타에서 나오므로 같은 `-gv_screenshotFrame` 으로 두 번
     *          찍어도 이미지가 다릅니다(같은 설정으로 두 번 실행하면 1.5% 어긋나서, 셰이더 변경으로 생기는 0.5% 차이를 가립니다).
     *          손대지 않은 대조군이 움직이면 하니스를 먼저 의심하세요. 회전만 멈추는 것으로는 부족합니다(사인파가 남아
     *          0.05% 흔들립니다).
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestAnimate, 1, "벤치의 시간 구동 변화(회전·상하 이동·스케일) (0=멈춤, 픽셀 비교 검증용)" );

    /**
     * @brief `-gv_stressTestUiMarkers=K`: 앞쪽 큐브 K 개에 화면 마커(`WidgetComponent` Screen, 숫자 글자)를 붙입니다(데미지 숫자가 많이 뜨는 경우를 재현합니다).
     * @details 마커는 프레임마다 월드 좌표를 화면에 투영해 배치합니다. 위젯 벤치(`-gv_stressTestUiWidgets`, 같은 게임의 `UIStressTestScreen`)와 함께 `GT.UI.*` 로 측정합니다.
     *          큐브 수(`-gv_stressTestMeshes`)보다 크면 큐브 수만큼 붙입니다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestUiMarkers, 0, "앞쪽 벤치 큐브 K 개에 화면 마커(숫자 글)를 붙인다 (0=사용 안 함)" );

    /**
     * @brief `-gv_stressTestMovePercent=<퍼센트>`: 프레임마다 위치와 스케일을 다시 쓰는 큐브의 비율입니다(기본값 100 은 전부).
     * @details "일부만 움직이는 씬"을 측정하기 위한 스위치입니다. 트랜스폼 플러시는 더티 루트만 순회하므로 그 이득은
     *          전부 움직이는 벤치에서는 보이지 않습니다. 10 이면 열 개 중 하나만 씁니다(index % 100 < percent).
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestMovePercent, 100, "프레임마다 위치·스케일을 다시 쓰는 큐브의 비율 (퍼센트, 기본 100)", 0, 100 );

    /**
     * @brief `-gv_stressTestInstanced=1`: 큐브를 GameObject 와 SceneComponent 없이 메시 인스턴스 배치(언리얼의 ISM 에 해당)로 만듭니다.
     * @details 같은 격자, 같은 움직임, 같은 시드를 쓰므로 이미지는 같아야 합니다. 플러시와 배치 트랜스폼 쓰기가 사라지는 대신 월드 행렬을
     *          항목에 바로 적습니다. 큐브별 머티리얼 인스턴스와 투명 비율은 이 모드에서 지원하지 않습니다(배치 하나에 메시와 머티리얼이 하나씩이기 때문입니다).
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestInstanced, 0, "1 이면 큐브를 GameObject 없이 메시 인스턴스 배치로 만든다 (기본 0)" );

    /**
     * @brief `-gv_stressTestLights=N`: 격자 위에 점광과 스포트라이트를 N 개 흩뿌립니다(주 광원은 별개입니다).
     * @details 라이트 수를 늘리면 픽셀당 루프가 길어집니다. 디퍼드는 화면 픽셀 수만큼, 포워드는
     *          오버드로를 포함한 픽셀 수만큼 루프를 돕니다. 그래서 두 경로의 라이트 비용이 어떻게 달라지는지를
     *          이 스위치 하나로 측정합니다(`-gv_deferredShading` 와 함께 씁니다).
     * @note 홀수 번째는 스포트라이트입니다. 점광만 두면 원뿔 감쇠 경로가 한 번도 실행되지 않습니다.
     * @note 기본값이 0 인 이유는 기존 측정과 스크린샷을 그대로 유지하기 위해서입니다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestLights, 0, "격자에 흩뿌릴 점광·스포트라이트 수 (주광은 별개)" );

    /**
     * @brief `-gv_stressTestLightRadius=<유닛>`: 벤치 라이트가 닿는 반경입니다(0 이면 격자 간격에서 정합니다).
     * @details 반경은 비용을 정하는 값입니다. 크면 한 픽셀에 닿는 라이트가 늘어 루프가 실제로 돌고,
     *          작으면 감쇠가 0 이라 일찍 빠져나갑니다. 타일 컬링의 효과를 측정하려면 이 값을 바꿔 봐야 합니다.
     */
    SW_TEST_GLOBAL_VARIABLE( float32, gv_stressTestLightRadius, 0.0f, "벤치 라이트 반경 (0=격자 간격에서 정한다)" );

    /**
     * @brief `-gv_stressTestGround=1`: 격자 아래에 바닥 평면을 깝니다.
     * @details 그림자를 눈으로 확인하려면 그림자를 받는 면이 있어야 합니다. 큐브만 떠 있으면 그림자는 다른
     *          큐브 위에만 생기는데, 큐브가 서로 떨어져 있어서 거의 보이지 않습니다. 그러면 그림자 투영이
     *          맞는지 이미지로 판단할 수 없습니다.
     * @note 기본값이 0 인 이유는 기존 측정과 스크린샷을 그대로 유지하기 위해서입니다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestGround, 0, "격자 아래에 바닥 평면을 깝니다 (그림자를 받는 면)" );

    /**
     * @brief `-gv_stressTestTickMovers=N`: 큐브마다 틱하는 무버 컴포넌트를 N 개 붙이고, 첫 번째가 틱 안에서 위치와 스케일을 씁니다.
     * @details 0 이면 게임 스레드가 틱 밖에서 배치로 씁니다. 1 은 게임플레이의 일반적인 패턴(`onTick` 안의 세터,
     *          병렬 틱 중이라 지연 경로를 탑니다)을 측정하고, 2 이상은 한 오브젝트에 틱 컴포넌트가 여럿일 때의 틱 디스패치
     *          비용을 측정합니다(나머지 무버는 틱만 실행합니다). 두 경로의 이미지는 같습니다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestTickMovers, 0, "큐브마다 틱 무버 컴포넌트 N 개 — 첫 번째가 틱 안에서 위치를 쓴다 (0=배치 쓰기)" );

    /**
     * @brief `-gv_stressTestSpawnChurn=N`: 프레임마다 큐브 N 개를 지우고 같은 위치에 새로 만듭니다(총알처럼 스폰이 잦은 게임의 패턴입니다). 캐릭터 · 프리팹 벤치도 저마다 N 개를 갈아 끼웁니다.
     * @details 스폰과 파괴 경로(이름 유일화, 풀, 레지스트리)와 "틱 멤버십이 매 프레임 바뀌는" 틱 레지스트리를 측정합니다. 새 큐브는 같은 메시
     *          종류와 기본 머티리얼을 쓰고, 무버(`-gv_stressTestTickMovers`)도 함께 붙습니다. `-gv_stressTestInstanced=1` 이면 인스턴스 격자 옆에 메시 컴포넌트 큐브 N 개를 따로 두고 그것을 돌립니다.
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestSpawnChurn, 0, "프레임마다 큐브 · 캐릭터 · 프리팹을 저마다 N 개씩 지우고 같은 자리에 새로 만든다 (스폰·파괴·틱 레지스트리 측정)", 0, MathUtil::kMaxInt32 );

    /**
     * @brief `-gv_stressTestAppearanceChurn=N`: N 프레임마다 프리팹 캐릭터(`-gv_stressTestCharacterPrefab`)마다 외형 씨앗을 바꿔 다시 입힙니다(게임 중 꾸미기 · 차림 교체가 잦은 게임의 패턴).
     * @details 씨앗은 `kAppearanceChurnSeeds` 개 안에서 돈다 — 차림 수가 유한해 구운 메시 캐시가 적중하기 시작하고, 수백 번 바꿔도 오브젝트 · 캐시 항목이 늘지 않아야 한다
     *          (시나리오 load/appearance_churn 이 `Scene.ObjectCount` · `Appearance.BakedMeshEntries` 로 본다). 외형이 없는 프리팹이면 아무것도 하지 않는다.
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestAppearanceChurn, 0, "N 프레임마다 벤치 캐릭터의 외형 씨앗을 바꿔 다시 입힌다 (0=끔 · 꾸미기 교체 · 캐시 · 수명 측정)", 0, MathUtil::kMaxInt32 );

    /**
     * @brief `-gv_stressTestViews=N`: 격자를 둘러보는 캡처 카메라(CCTV) N 개를 둡니다(렌더 텍스처 512², 프레임마다 그립니다).
     * @details 추가 뷰의 비용(컬링 항목, 풀, 그림자 패스, 기록)을 측정합니다. 한 프레임에 그리는 추가 뷰는 `gv_renderViewBudget`(뷰 수)과 `gv_renderViewMegapixelBudget`(픽셀 합)이 제한합니다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestViews, 0, "격자를 둘러보는 캡처 카메라(렌더 텍스처 512²) 수 (0=사용 안 함)" );

    /**
     * @brief `-gv_stressTestRig=N` — 후처리 리그를 건 기사 N 명(1 이면 데모 장면, 여럿이면 리그 비용 측정).
     * @details 기사마다 무기(쇠뇌) · 망토 유닛이 자식으로 붙는다. 비용을 측정하려면 `-gv_stressTestRigEnabled=0` 과 짝으로 돌려
     *          `GT.Animation.evaluate` 차이를 기사 수로 나눈다.
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestRig, 0, "후처리 리그 데모 기사 수 (0=사용 안 함, 발 디딤 · 시선 · 왼손 IK · 망토 스프링)", 0, MathUtil::kMaxInt32 );

    /** @brief `-gv_stressTestRigEnabled=0` — 리그 컴포넌트를 끈 채 세웁니다(리그 비용 대조군). */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestRigEnabled, 1, "리그 데모의 PoseModifierComponent 를 켤지 (0=대조군)" );

    /** @brief `-gv_stressTestRigView=N` — 리그 데모 카메라(기사 한 명일 때): 0 왼쪽 앞(시선 · 왼손 · 발) · 1 정면 · 2 오른쪽 옆(쇠뇌 · 망토) · 3 오른쪽 뒤(망토 · 발). */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestRigView, 0, "리그 데모 카메라 (0 왼쪽 앞 · 1 정면 · 2 오른쪽 옆 · 3 오른쪽 뒤)", 0, 3 );

    struct StressTestScene::FramingOps
    {
        void ( *_pCapture )( const StressTestScene& self, FramingInput& outInput ); ///< 맞춤 함수가 읽는 값만 채운다
        void ( *_pFrame )( StressTestScene& self, Scene* pScene );

        static void captureNothing( const StressTestScene&, FramingInput& ) {} ///< 배치는 세울 때 정해지고 바뀌지 않는다(`StressTestPrefabField::getLayout`)
        static void captureGrid( const StressTestScene& self, FramingInput& outInput ) { outInput.gridSide = self._benchGridSide; }
        /** @brief 줄 · 격자의 깊이를 gv_stressTestCharacters · gv_stressTestCharacterColumns 에서 계산합니다(frameCharacterCameras). */
        static void captureCharacterRows( const StressTestScene&, FramingInput& outInput )
        {
            outInput.characters = gv_stressTestCharacters;
            outInput.columns    = gv_stressTestCharacterColumns;
        }
        static void captureFaces( const StressTestScene&, FramingInput& outInput ) { outInput.faces = gv_stressTestFaces; }
        static void captureRig( const StressTestScene& self, FramingInput& outInput )
        {
            outInput.rigCount = static_cast<uint32>( self._listRigBody.size() );
            outInput.rigView  = gv_stressTestRigView;
        }

        static void frameGrid( StressTestScene& self, Scene* pScene ) { self.frameCameras( pScene, self._benchGridSide, self._settings._cubeSpacing ); }
        static void framePrefab( StressTestScene& self, Scene* pScene )
        {
            const StressTestGridLayout& layout = self._prefabField.getLayout();
            self.frameCharacterCameras( pScene, layout.computeHalfExtent( self._settings._characterMinHalfExtent ), layout.computeDepth() );
        }
        static void frameCharacters( StressTestScene& self, Scene* pScene )
        {
            const StressTestGridLayout layout = self.makeCharacterLayout();
            self.frameCharacterCameras( pScene, layout.computeHalfExtent( self._settings._characterMinHalfExtent ), layout.computeDepth() );
        }
        static void frameCombat( StressTestScene& self, Scene* pScene ) { self.frameCharacterCameras( pScene, self._settings._combatHalfExtent, self.makeCharacterLayout().computeDepth() ); }
        static void frameRagdolls( StressTestScene& self, Scene* pScene ) { self.frameCharacterCameras( pScene, self._ragdollHalfExtent, self.makeCharacterLayout().computeDepth() ); }
        static void frameFaces( StressTestScene& self, Scene* pScene ) { self.frameFaceCameras( pScene ); }
        static void frameRig( StressTestScene& self, Scene* pScene ) { self.frameRigCameras( pScene ); }
    };

    struct StressTestScene::FramingRows
    {
        FramingOps _grid{ &FramingOps::captureGrid, &FramingOps::frameGrid };                     ///< 큐브 격자(기본).
        FramingOps _prefab{ &FramingOps::captureNothing, &FramingOps::framePrefab };              ///< `-gv_stressTestPrefab` 프리팹 격자.
        FramingOps _character{ &FramingOps::captureCharacterRows, &FramingOps::frameCharacters }; ///< `-gv_stressTestCharacters` 캐릭터 줄(또는 격자).
        FramingOps _combat{ &FramingOps::captureCharacterRows, &FramingOps::frameCombat };        ///< `-gv_stressTestCombat` 전투 연출.
        FramingOps _ragdoll{ &FramingOps::captureCharacterRows, &FramingOps::frameRagdolls };     ///< `-gv_stressTestRagdolls` 래그돌 군중.
        FramingOps _rig{ &FramingOps::captureRig, &FramingOps::frameRig };                        ///< `-gv_stressTestRig` 후처리 리그 기사.
        FramingOps _face{ &FramingOps::captureFaces, &FramingOps::frameFaces };                   ///< `-gv_stressTestFaces` 테스트 머리 줄.

        static const FramingRows& get()
        {
            static constexpr FramingRows kRows{};
            return kRows;
        }

        /** @brief @p framing 이 몇째 줄인지입니다. 큰 쪽이 카메라를 정한다. */
        static uint32 getOrder( const FramingOps& framing ) { return static_cast<uint32>( &framing - StructRows<FramingRows, FramingOps>::view( get() ).data() ); }
    };

    StressTestScene::StressTestScene()
        : _settings{}
        , _listBenchMesh{}
        , _listInstanceBatch{}
        , _instanceCubeCount{ 0 }
        , _churnCursor{ 0 }
        , _listMeshVariant{}
        , _listTransformWrite{}
        , _keyLight{}
        , _listBenchExtra{}
        , _listCharacter{}
        , _prefabField{}
        , _glassMaterial{ nullptr }
        , _listChurnInstance{}
        , _churnRandom{}
        , _characterChurnCursor{ 0 }
        , _churnFrame{ 0 }
        , _appearanceChurnFrame{ 0 }
        , _benchElapsed{ 0.0f }
        , _benchGridSide{ 0 }
        , _probeFrame{ 0 }
        , _bRefreshedCameras{ SW_FALSE }
        , _reserved{ 0 }
        , _listRigBody{}
        , _listRagdoll{}
        , _listSpeakingFace{}
        , _ragdollHalfExtent{ 0.0f }
        , _ragdollFrame{ 0 }
        , _rigLookTarget{}
        , _framedInput{}
        , _pFraming{ &FramingRows::get()._grid }
    {
    }

    StressTestScene::~StressTestScene() = default;

    bool StressTestScene::isActive() const
    {
        return _listBenchMesh.empty() == false || _listInstanceBatch.empty() == false || _pFraming != &FramingRows::get()._grid;
    }

    bool StressTestScene::spawnFromGlobals()
    {
        // 커맨드라인은 게임에 열려 있지 않지만(CommandLine HostOnly), 이 스위치는
        // 이 모듈이 선언한다(이 파일 위쪽). 그래서 이름으로 조회하지 않고 그대로 읽는다.
        // 주의: 문자열 조회는 이름을 잘못 쓰면 조용히 0 으로 읽힌다.
        const bool bNoBenchmarkRequested = gv_stressTestMeshes <= 0 && gv_stressTestCharacters <= 0 && gv_stressTestFaces <= 0 && gv_stressTestRig <= 0 && gv_stressTestCombat <= 0 && gv_stressTestRagdolls <= 0;
        if ( bNoBenchmarkRequested && StressTestPrefabField::isRequested() == false )
            return false;
        // 배치 값과 튜닝 값의 원본은 데이터입니다. 읽지 못해도 코드에 있는 값으로 대신 만들지 않습니다. 대신 만들면 기준 이미지와 다른 이미지가 나옵니다.
        if ( StressTestSceneSettings::loadForGame( _settings ) == false )
            return false;

        if ( gv_stressTestMeshes > 0 )
            spawn( static_cast<uint32>( gv_stressTestMeshes ) );
        if ( gv_stressTestCharacters > 0 )
            spawnCharacters( static_cast<uint32>( gv_stressTestCharacters ) );
        if ( gv_stressTestFaces > 0 )
            spawnFaces( static_cast<uint32>( gv_stressTestFaces ) );
        if ( gv_stressTestRig > 0 )
            spawnRigCharacters( static_cast<uint32>( gv_stressTestRig ) );
        if ( gv_stressTestCombat > 0 )
            spawnCombat();
        if ( gv_stressTestRagdolls > 0 )
            spawnRagdolls( static_cast<uint32>( gv_stressTestRagdolls ) );
        if ( StressTestPrefabField::isRequested() )
            spawnPrefabs();
        return isActive();
    }

    void StressTestScene::despawn()
    {
        Scene* const       pScene       = game::ActiveSceneUtil::findActiveScene();
        GameObjectManager* pObjects     = ( pScene != nullptr ) ? pScene->getObjectManager() : nullptr;
        uint32             removedCount = 0;
        if ( pObjects != nullptr )
        {
            // 핸들이 해석되면 그 소유 오브젝트를 지운다. 이미 없으면(씬이 바뀌었으면) 할 일이 없다.
            for ( const TComponentHandle<MeshComponent>& handle : _listBenchMesh )
            {
                if ( Component* pComp = pObjects->resolveComponent( handle ) )
                {
                    pObjects->destroyGameObject( &pComp->getOwner() );
                    ++removedCount;
                }
            }
            if ( Component* pLight = pObjects->resolveComponent( _keyLight ) )
            {
                pObjects->destroyGameObject( &pLight->getOwner() );
                ++removedCount;
            }

            // 흩뿌린 라이트와 바닥도 벤치가 만든 오브젝트이므로 같이 정리합니다.
            for ( const ComponentHandle& handle : _listBenchExtra )
            {
                if ( Component* pComp = pObjects->resolveComponent( handle ) )
                {
                    pObjects->destroyGameObject( &pComp->getOwner() );
                    ++removedCount;
                }
            }
            for ( BenchCharacter& character : _listCharacter )
            {
                removedCount += destroyCharacter( *pObjects, character );
            }
        }
        removedCount += _prefabField.despawn( pObjects );

        // 만든 수와 정리한 수가 같아야 합니다. 리로드와 백엔드 교체는 despawn 과 spawn 을 한 쌍으로
        // 실행하는데, 정리되지 않은 오브젝트는 그때마다 한 벌씩 쌓여서 다음 측정을 오염시킵니다.
        SW_LOG_INFO_ID( "StressTestScene.CleanedUpObjectsCubes", "[Bench] Cleaned up %# objects (cubes %#, characters %#, others %#).",
                        removedCount, static_cast<uint32>( _listBenchMesh.size() ), static_cast<uint32>( _listCharacter.size() ),
                        static_cast<uint32>( _listBenchExtra.size() ) );
        _listBenchMesh.clear();
        _listInstanceBatch.clear(); // 소멸자가 레지스트리에서 빠진다
        _instanceCubeCount = 0;
        _listBenchExtra.clear();
        _listCharacter.clear();
        _churnCursor          = 0; // 다시 세운 목록이 짧으면 남은 번호가 목록 밖을 가리킨다
        _characterChurnCursor = 0;
        _listRigBody.clear();
        _listRagdoll.clear(); // 리로드 길은 같은 객체에 다시 spawn 한다 — 남기면 죽은 핸들이 쌓여 총수 · 위상이 밀린다
        _listSpeakingFace.clear();
        _ragdollFrame  = 0;
        _rigLookTarget = {};
        _listChurnInstance.clear();
        // 정리한 뒤에는 맞출 장면이 없습니다. 격자 모드로 되돌리고 입력도 지금 값으로 맞춰 두어 update 가 헛맞춤을 하지 않게 합니다.
        _pFraming    = &FramingRows::get()._grid;
        _framedInput = captureFramingInput( pScene );
        _keyLight    = {};
    }

    GameObject* StressTestScene::createBenchObject( GameObjectManager& objects, const hashed_string& name )
    {
        GameObject* const pObject = objects.createGameObject( name );
        if ( pObject != nullptr )
            pObject->setTransient( true );
        return pObject;
    }

    Scene* StressTestScene::ensureBenchScene()
    {
        SceneSubsystem* pSceneManager = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
        if ( pSceneManager == nullptr )
            return nullptr;

        // createScene 은 Scene::initialize 를 부르지 않습니다. 기본 머티리얼 획득, 기본 카메라,
        // 메시 기본값 바인딩이 모두 그 안에 있습니다. 그래서 createScene 으로 만든 씬의 메시는
        // 머티리얼이 없어서, 배치는 만들어져도 화면에는 아무것도 나오지 않습니다.
        Scene* pScene = pSceneManager->getActiveScene();
        if ( pScene == nullptr )
            pScene = pSceneManager->createEmptyActiveScene( "StressTestScene" );
        if ( pScene == nullptr )
        {
            SW_LOG_ERROR_ID( "StressTestScene.FailedCreateScene", "[Bench] Failed to create the scene." );
            return nullptr;
        }
        pScene->resolveActiveGameCamera();
        return pScene;
    }

    bool StressTestScene::createMeshVariants( uint32 variantCount, uint32 shapeCount )
    {
        // 같은 기하를 여러 객체로 만들면 배치만 갈립니다. 도형을 섞으면 배치마다 정점 수가 달라져서
        // 간접 인자, 정점 버퍼 바인딩, 바운드 반경이 전부 다른 값을 씁니다.
        _listMeshVariant.clear();
        _listMeshVariant.reserve( variantCount );
        for ( uint32 variantIndex = 0; variantIndex < variantCount; ++variantIndex )
        {
            const string_view shapeID = kArrBenchShape[variantIndex % shapeCount];
            shared_ptr<Mesh>  variant = PrimitiveMeshBuilder::createPrimitive( shapeID, PrimitiveVertexColor::Diagnostic );
            if ( variant == nullptr )
            {
                SW_LOG_ERROR_ID( "StressTestScene.FailedCreateShape", "[Bench] Failed to create shape '%#'.", shapeID );
                return false;
            }
            // GPU 모프는 옵트인입니다. 유니티의 vertexBufferTarget 옵트인에 해당합니다. 켠 메시만 풀에 들어갑니다.
            if ( gv_stressTestMeshMorph != 0 )
                variant->setGPUMorphEnabled( true );
            _listMeshVariant.push_back( MeshVariant{ std::move( variant ), string{} } );
        }
        return true;
    }

    bool StressTestScene::createScanPropVariants()
    {
        _listMeshVariant.clear();
        if ( _settings._listScanProp.empty() )
        {
            SW_LOG_ERROR_ID( "StressTestScene.GvStressTestScanPropsButBench", "[Bench] -gv_stressTestScanProps=1 but the bench settings list no scan props (_listScanProp)." );
            return false;
        }
        for ( const StressTestScanProp& prop : _settings._listScanProp )
        {
            // 머티리얼은 컴포넌트가 경로로 캐시에서 확보해야 GPU 자원이 만들어진다(`MaterialCache::AcquireMode::Draw`) — 직접 읽은 Material 은 그려지지 않는다.
            MeshVariant variant{ MeshCache::load( prop._mesh, MeshCPUAccess::ReleaseAfterUpload ), prop._material.path() };
            if ( variant._mesh == nullptr || AssetIO::hasAsset( prop._material.getAssetID() ) == false )
            {
                SW_LOG_ERROR_ID( "StressTestScene.FailedReadScanProp", "[Bench] Failed to read scan prop %# (material %#) - run App --import-models.", prop._mesh.c_str(), prop._material.c_str() );
                _listMeshVariant.clear();
                return false;
            }
            _listMeshVariant.push_back( std::move( variant ) );
        }
        return true;
    }

    void StressTestScene::createTransparentMaterials( vector<shared_ptr<MaterialInstance>>& outList )
    {
        // 투명은 별도 머티리얼 에셋으로 만듭니다. 블렌드 모드가 머티리얼의 속성이고, 알파 사용 여부가
        // 셰이더 퍼뮤테이션(MATERIAL_BLEND_TRANSLUCENT)을 가르기 때문입니다. 주의: 메시에 플래그를 설정하면
        // 불투명으로 컴파일된 머티리얼을 블렌딩으로 그리는 어긋난 상태가 됩니다.
        //
        // 인스턴스는 소수만 만들어 돌려 씁니다. 큐브마다 하나씩 주면 배치가 인스턴스마다 갈라져서 한
        // 배치에 투명 인스턴스가 하나뿐이고, 그러면 배치 안의 정렬(instance_sort 가 되돌리는 그 순서)이
        // 한 번도 검사되지 않습니다.
        constexpr uint32 kTransparentMaterialCount = 3;
        outList.assign( kTransparentMaterialCount, nullptr );
        if ( _glassMaterial == nullptr )
        {
            _glassMaterial = Material::create();
            if ( _glassMaterial->loadFromAsset( _settings._glassMaterial.getAssetID() ) == false )
            {
                SW_LOG_WARNING_ID( "StressTestScene.FailedReadTransparentMaterial", "[Bench] Failed to read the transparent material - skipping the transparent cubes." );
                _glassMaterial.reset();
            }
        }
        for ( uint32 slot = 0; slot < kTransparentMaterialCount && _glassMaterial != nullptr; ++slot )
        {
            shared_ptr<MaterialInstance> instance = MaterialInstance::create( _glassMaterial.get() );
            const SRGBColor              tint     = makeBenchColor( slot * StressTestSceneInternal::kGlassTintStride + StressTestSceneInternal::kGlassTintOffset );
            // 알파를 눈에 띄게 낮춥니다. 1.0 에 가까우면 블렌딩이 적용됐는지 이미지로 구분할 수 없습니다.
            const float32 alpha = _settings._transparentAlphaBase + _settings._transparentAlphaStep * static_cast<float32>( slot );
            instance->setLinearColorParameter( kMaterialStandardProperties._color.makeName(), SRGBColor{ tint._r, tint._g, tint._b, alpha }.toLinear() );
            _listChurnInstance.push_back( instance );
            outList[slot] = std::move( instance );
        }
    }

    void StressTestScene::spawnInstancedGrid( GameObjectManager* pObjects, Material* pSceneMaterial, uint32 meshCount, uint32 meshVariantCount, uint32 side, float32 origin )
    {
        // 씬 컴포넌트 없이 메시 종류마다 배치 하나를 만듭니다. 큐브 i 는 배치 i % 종류수 의 항목 i / 종류수 입니다. 격자와 시드는 컴포넌트
        // 경로와 같으므로 이미지가 같아야 합니다(픽셀 비교로 검증합니다). 큐브별 머티리얼 인스턴스와 투명 비율은 이 모드에 없습니다.
        _listInstanceBatch.clear();
        _listInstanceBatch.reserve( meshVariantCount );
        for ( uint32 variantIndex = 0; variantIndex < meshVariantCount; ++variantIndex )
        {
            const uint32 entryCount = ( meshCount - variantIndex + meshVariantCount - 1 ) / meshVariantCount;
            _listInstanceBatch.push_back( sw::make_shared<MeshInstanceBatch>( _listMeshVariant[variantIndex]._mesh, pSceneMaterial, nullptr, entryCount, ProcessorType::CPU ) );
        }
        for ( uint32 index = 0; index < meshCount; ++index )
        {
            const uint32       col = index % side;
            const uint32       row = index / side;
            const float3       position{ origin + static_cast<float32>( col ) * _settings._cubeSpacing, 0.0f, origin + static_cast<float32>( row ) * _settings._cubeSpacing };
            MeshInstanceBatch& batch = *_listInstanceBatch[index % meshVariantCount];
            const uint32       entry = index / meshVariantCount;
            batch.setWorld( entry, float4x4::makeTrs( position, float3{ 0.0f, 0.0f, 0.0f }, float3{ 1.0f, 1.0f, 1.0f } ) );
            if ( gv_stressTestAnimate != 0 )
                batch.setSpinSeed( entry, index + 1u );
        }
        for ( const shared_ptr<MeshInstanceBatch>& batch : _listInstanceBatch )
        {
            pObjects->getPrimitiveRegistry().addInstanceBatch( batch.get() );
        }
        _instanceCubeCount = meshCount;
    }

    void StressTestScene::spawnCubeGrid( GameObjectManager* pObjects, Material* pSceneMaterial, uint32 meshCount, uint32 side, float32 origin, uint32 transparentPercent,
                                         const vector<shared_ptr<MaterialInstance>>& listTransparentMaterial )
    {
        // 큐브별 머티리얼 인스턴스는 배치를 가르는 부하이므로 기본 측정에서는 꺼 둡니다(`gv_stressTestMaterialInstances`).
        const bool bPerCubeMaterial = ( gv_stressTestMaterialInstances != 0 );
        const bool bHasTransparent  = listTransparentMaterial.empty() == false && listTransparentMaterial[0] != nullptr;
        for ( uint32 index = 0; index < meshCount; ++index )
        {
            MeshComponent* pMesh = spawnCube( pObjects, pSceneMaterial, index, side, origin );
            if ( pMesh == nullptr )
                continue;
            if ( gv_stressTestMaterialChurnKeyword > 0 )
                pMesh->setMaterialPath( _settings._permutationMaterial.path() ); // 흔들 런타임 스위치를 선언한 머티리얼
            _listBenchMesh.push_back( TComponentHandle<MeshComponent>{ pMesh } );

            // 큐브마다 자기 머티리얼 인스턴스를 줍니다. 색이 달라지는 것도 목적이지만, 배치 키가
            // 인스턴스 포인터를 포함하므로 배치가 1개에서 N개로 갈라집니다. 그래야 배치와 드로우 경로가
            // 실제 부하를 받습니다(전부 같은 인스턴스면 drawInstanced 한 번으로 끝납니다).
            // 기본 측정과 부하 형태가 다르므로 옵트인으로 둡니다.
            Material* pCubeMaterial = pMesh->getMaterial(); // 원시 도형은 씬 기본, 스캔 소품은 자기 머티리얼(spawnCube)
            if ( bPerCubeMaterial && pCubeMaterial != nullptr )
            {
                shared_ptr<MaterialInstance>       instance    = MaterialInstance::create( pCubeMaterial );
                const vector<AssetRef<Texture2D>>& listTexture = _settings._listBenchTexture;
                if ( gv_stressTestMaterialTextures != 0 && listTexture.empty() == false )
                    instance->setTextureParameter( kMaterialStandardProperties._albedoMap.makeName(), listTexture[index % listTexture.size()].path() ); // 씬 기본 머티리얼의 알베도 맵
                else
                    instance->setLinearColorParameter( kMaterialStandardProperties._color.makeName(), makeBenchColor( index ).toLinear() );
                _listChurnInstance.push_back( instance );
                pMesh->setMaterialInstance( std::move( instance ) );
            }
            // 일부를 투명으로 만듭니다. 블렌드 모드가 배치를 가르고, 컬링이 압축한 순서를 instance_sort 가
            // 깊이순으로 되돌립니다. 투명 큐브끼리는 머티리얼 인스턴스를 나눠 쓰므로 한 배치에 여럿 들어갑니다.
            if ( isBenchTransparent( index, transparentPercent ) && bHasTransparent )
            {
                // 블렌드 모드는 머티리얼이 정하므로 메시에는 따로 설정하지 않습니다.
                pMesh->setMaterial( _glassMaterial.get() );
                pMesh->setMaterialInstance( listTransparentMaterial[index % listTransparentMaterial.size()] );
            }
        }
    }

    void StressTestScene::finishGrid( Scene* pScene, uint32 side )
    {
        const float32 halfExtent = computeHalfExtentOf( side, _settings._cubeSpacing );
        spawnLight( pScene, halfExtent );
        spawnBenchLights( pScene, halfExtent );
        spawnGround( pScene, halfExtent );
        _benchGridSide = side;
        applyFraming( pScene, FramingRows::get()._grid );
        spawnBenchViews( pScene, halfExtent );
    }

    void StressTestScene::spawn( uint32 meshCount )
    {
        Scene* pScene = ensureBenchScene();
        if ( pScene == nullptr )
            return;

        GameObjectManager* pObjects = pScene->getObjectManager();
        if ( pObjects == nullptr )
            return;

        Material* pSceneMaterial = pScene->getMaterial();
        if ( pSceneMaterial == nullptr )
            SW_LOG_WARNING_ID( "StressTestScene.SceneNoDefaultMaterial", "[Bench] The scene has no default material - cubes may be invisible." );

        // 메시 종류 수입니다. 배치 키에 메시가 들어가므로 종류 수가 곧 배치 수입니다. 1 이면 배치가 하나로 합쳐져서
        // 드로우 경로(드로우별 상수와 바인딩)를 전혀 측정하지 못합니다. 실제 씬은 늘 여러 메시를 씁니다.
        uint32 meshVariantCount = static_cast<uint32>( static_cast<int32>( gv_stressTestMeshVariants ) );
        meshVariantCount        = MathUtil::min( meshVariantCount, meshCount );

        // 도형을 몇 종 섞을지 정합니다. 1 이면 큐브만 씁니다(기존 측정과 스크린샷을 유지합니다). 스캔 소품이면 종류 = 소품이다.
        const uint32 shapeCount = static_cast<uint32>(
            static_cast<int32>( gv_stressTestMeshShapes ) );
        if ( gv_stressTestScanProps != 0 )
        {
            // 인스턴스 배치는 머티리얼 포인터 하나를 받는다 — 소품 머티리얼을 캐시에서 쥐고 놓는 수명은 컴포넌트 경로에만 있다.
            if ( gv_stressTestInstanced != 0 )
            {
                SW_LOG_ERROR_ID( "StressTestScene.GvStressTestScanPropsDrawsThrough", "[Bench] -gv_stressTestScanProps=1 draws through mesh components - it cannot be combined with -gv_stressTestInstanced=1." );
                return;
            }
            if ( createScanPropVariants() == false )
                return;
            meshVariantCount = MathUtil::min( static_cast<uint32>( _listMeshVariant.size() ), meshCount );
        }
        else if ( createMeshVariants( meshVariantCount, shapeCount ) == false )
        {
            return;
        }

        // 정사각에 가까운 격자로 흩어 놓습니다. 전부 같은 메시와 머티리얼이라 배치가 하나로 합쳐지는데,
        // 이것이 지금 렌더러의 기본 경로(배치당 drawInstanced 한 번)를 측정하는 조건입니다.
        const uint32  side   = static_cast<uint32>( MathUtil::sqrt( static_cast<float32>( meshCount ) ) ) + 1;
        const float32 origin = -0.5f * static_cast<float32>( side - 1 ) * _settings._cubeSpacing;

        _listBenchMesh.clear();
        _listBenchMesh.reserve( meshCount );
        _listBenchExtra.clear();

        const uint32 transparentPercent =
            static_cast<uint32>( static_cast<int32>( gv_stressTestTransparent ) );
        vector<shared_ptr<MaterialInstance>> listTransparentMaterial;
        if ( transparentPercent > 0 )
            createTransparentMaterials( listTransparentMaterial );

        if ( gv_stressTestInstanced != 0 )
        {
            if ( gv_stressTestMaterialInstances != 0 || transparentPercent > 0 )
                SW_LOG_WARNING_ID( "StressTestScene.GvStressTestInstancedDoesNot", "[Bench] -gv_stressTestInstanced=1 does not support per-cube material instances or a transparent ratio - ignoring them." );
            spawnInstancedGrid( pObjects, pSceneMaterial, meshCount, meshVariantCount, side, origin );
            // 스폰 · 소멸 부하(`-gv_stressTestSpawnChurn`)는 인스턴스 격자 위에 메시 컴포넌트 큐브를 그 수만큼 따로 두고 `updateSpawnChurn` 이 프레임마다 지우고 새로 만든다 —
            // 큰 인스턴스 집합 옆에서 프리미티브 몇 개가 드나드는 씬(GPUScene 부분 수집 측정, load/instance_churn)이다.
            const uint32 churnCubeCount = MathUtil::min( static_cast<uint32>( static_cast<int32>( gv_stressTestSpawnChurn ) ), meshCount );
            for ( uint32 index = 0; index < churnCubeCount; ++index )
            {
                if ( MeshComponent* pMesh = spawnCube( pObjects, pSceneMaterial, index, side, origin ) )
                    _listBenchMesh.push_back( TComponentHandle<MeshComponent>{ pMesh } );
            }
            finishGrid( pScene, side );
            SW_LOG_INFO_ID( "StressTestScene.SceneCreatedCubesInstanced", "[Bench] In scene '%#', created %# cubes in %# instanced batches (%#x%# grid, no GameObject).",
                            pScene->getName(), meshCount, meshVariantCount, side, side );
            return;
        }

        spawnCubeGrid( pObjects, pSceneMaterial, meshCount, side, origin, transparentPercent, listTransparentMaterial );
        finishGrid( pScene, side );

        SW_LOG_INFO_ID( "StressTestScene.MeshVariantsBatchCount", "[Bench] %# mesh variants (= batch count), %# shapes. Change them with -gv_stressTestMeshVariants and -gv_stressTestMeshShapes.",
                        meshVariantCount, shapeCount );
        SW_LOG_INFO_ID( "StressTestScene.SceneCreatedCubesX", "[Bench] In scene '%#', created %# cubes in a %#x%# grid.",
                        pScene->getName(), static_cast<uint32>( _listBenchMesh.size() ), side, side );
    }

    void StressTestScene::spawnCharacters( uint32 characterCount )
    {
        Scene* pScene = ensureBenchScene();
        if ( pScene == nullptr )
            return;
        GameObjectManager* pObjects = pScene->getObjectManager();
        if ( pObjects == nullptr )
            return;

        const string prefabPath = gv_stressTestCharacterPrefab.getPath();
        if ( prefabPath.empty() == false && pObjects->getSceneEngineSubsystems()._pAssetManager == nullptr )
        {
            SW_LOG_ERROR_ID( "StressTestScene.CharacterPrefabNoAssets", "[Bench] Character prefab '%#' cannot be spawned - there is no asset manager", prefabPath );
            return;
        }
        _listCharacter.reserve( characterCount );
        for ( uint32 index = 0; index < characterCount; ++index )
        {
            _listCharacter.emplace_back();
            if ( spawnCharacter( *pObjects, index, _listCharacter.back() ) == false )
                return;
        }

        const float32 halfExtent = makeCharacterLayout().computeHalfExtent( _settings._characterMinHalfExtent );
        spawnLight( pScene, halfExtent );
        spawnGround( pScene, halfExtent );
        applyFraming( pScene, FramingRows::get()._character );
        SW_LOG_INFO_ID( "StressTestScene.ScenePlacedSkinnedCharacters", "[Bench] In scene '%#', placed %# skinned characters (%#).", pScene->getName(), characterCount,
                        prefabPath.empty() ? string_view( _settings._knightMesh ) : prefabPath );
    }

    bool StressTestScene::spawnCharacter( GameObjectManager& objects, uint32 index, BenchCharacter& outCharacter ) const
    {
        StringBuilder<constant::buffer::kMax64> nameBuilder;
        nameBuilder.append( "StressTestCharacter_" ).append( index );
        const string prefabPath = gv_stressTestCharacterPrefab.getPath();
        const float3 position   = makeCharacterLayout().computePosition( index );
        const float3 rotation{ 0.0f, MathUtil::kPi, 0.0f }; // 기사는 +Z 방향을 봅니다. 카메라(-Z 쪽)를 보도록 돌립니다.
        if ( prefabPath.empty() == false )
        {
            GameObject*            pSpawned = PrefabCache::spawnInScene( objects, prefabPath, SpawnLifetime::Derived, nameBuilder.c_str() );
            SkeletalMeshComponent* pBody    = pSpawned != nullptr ? pSpawned->getComponent<SkeletalMeshComponent>() : nullptr;
            if ( pBody == nullptr )
            {
                SW_LOG_ERROR_ID( "StressTestScene.CharacterPrefabNoBody", "[Bench] Character prefab '%#' did not spawn an object with a skeletal mesh", prefabPath );
                objects.destroyGameObject( pSpawned );
                return false;
            }
            pBody->setLocalPosition( position );
            pBody->setLocalRotation( rotation );
            outCharacter._body = pBody->getHandle();
            return gv_stressTestCharacterBlend == 0 || randomizeBlendParameters( *pSpawned, index );
        }
        GameObject*                pObject   = createBenchObject( objects, hashed_string( nameBuilder.c_str(), nameBuilder.size() ) );
        SkeletalMeshComponent*     pMesh     = pObject != nullptr ? pObject->addComponent<SkeletalMeshComponent>() : nullptr;
        SkeletalAnimatorComponent* pAnimator = pObject != nullptr ? pObject->addComponent<SkeletalAnimatorComponent>() : nullptr;
        if ( pMesh == nullptr || pAnimator == nullptr )
        {
            SW_LOG_ERROR_ID( "StressTestScene.CharacterNotCreated", "[Bench] 캐릭터 %# 의 오브젝트나 컴포넌트를 만들지 못했다", index );
            objects.destroyGameObject( pObject );
            return false;
        }
        pMesh->setShareCrowdPose( gv_stressTestCrowdShare != 0 );
        pMesh->setMeshID( _settings._knightMesh );
        pMesh->setMaterialPath( _settings._knightMaterial );
        pMesh->setSkeletonPath( _settings._knightSkeleton );
        pMesh->resolveRenderAssets();
        pMesh->setLocalPosition( position );
        pMesh->setLocalRotation( rotation );
        pAnimator->setAnimationSetPath( _settings._knightClips.c_str() );
        pAnimator->setInitialState( ( index % 2u ) == 0 ? _settings._characterEvenClip.c_str() : _settings._characterOddClip.c_str() );
        if ( gv_stressTestCharacterStagger != 0 )
        {
            // 결정적 해시를 씁니다. 실행마다 같은 이미지여야 비교할 수 있습니다.
            const uint32 hash = ( index + 1u ) * StressTestSceneInternal::kIndexHashMultiplier;
            pAnimator->setInitialTime( unorm16::fromRaw( static_cast<uint16>( hash >> 16 ) ).toFloat() * _settings._characterStagger.toSecondsFloat32() );
        }
        outCharacter._body = pMesh->getHandle();
        spawnCharacterParts( objects, index, pMesh, outCharacter._listPart );
        return true;
    }

    uint32 StressTestScene::destroyCharacter( GameObjectManager& objects, BenchCharacter& inoutCharacter )
    {
        uint32 removedCount = 0;
        inoutCharacter._listPart.push_back( inoutCharacter._body ); // 부품을 먼저 지운다 — 리더 포즈 · 리그 대상인 몸이 마지막이다
        for ( const ComponentHandle& handle : inoutCharacter._listPart )
        {
            Component* pComponent = objects.resolveComponent( handle );
            if ( pComponent == nullptr )
                continue;
            objects.destroyGameObject( &pComponent->getOwner() );
            ++removedCount;
        }
        // 목록의 용량은 남긴다 — 스폰 · 소멸 부하는 같은 자리에 곧바로 다시 세운다.
        inoutCharacter._body = ComponentHandle{};
        inoutCharacter._listPart.clear();
        return removedCount;
    }

    void StressTestScene::spawnPrefabs()
    {
        Scene* const pScene = ensureBenchScene();
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
            return;
        if ( _prefabField.spawn( *pScene->getObjectManager(), _settings._characterSpacing ) == false )
            return;
        const float32 halfExtent = _prefabField.getLayout().computeHalfExtent( _settings._characterMinHalfExtent );
        spawnLight( pScene, halfExtent );
        spawnGround( pScene, halfExtent );
        applyFraming( pScene, FramingRows::get()._prefab );
    }

    StressTestGridLayout StressTestScene::makeCharacterLayout() const
    {
        const uint32 count   = static_cast<uint32>( MathUtil::max( static_cast<int32>( gv_stressTestCharacters ), 1 ) );
        const uint32 columns = static_cast<uint32>( MathUtil::max( static_cast<int32>( gv_stressTestCharacterColumns ), 0 ) );
        return StressTestGridLayout::make( count, columns, _settings._characterSpacing );
    }

    bool StressTestScene::randomizeBlendParameters( GameObject& character, uint32 characterIndex ) const
    {
        SkeletalAnimatorComponent* pAnimator         = character.getComponent<SkeletalAnimatorComponent>();
        const bool                 bParameterMissing = _settings._characterBlendParameterX.empty() || _settings._characterBlendParameterY.empty();
        if ( pAnimator == nullptr || bParameterMissing )
        {
            SW_LOG_ERROR_ID( "StressTestScene.CharacterBlendUnavailable", "[Bench] -gv_stressTestCharacterBlend needs a prefab with a skeletal animator and both blend parameter names in the bench data" );
            return false;
        }
        // 결정적 해시를 씁니다. 실행마다 같은 이미지여야 비교할 수 있습니다. 아래 · 위 16 비트를 두 축에 나눕니다.
        const uint32           hash       = ( characterIndex + 1u ) * StressTestSceneInternal::kIndexHashMultiplier;
        const float32          alphaX     = static_cast<float32>( hash & StressTestSceneInternal::kHashHalfMask ) / StressTestSceneInternal::kHashHalfMax;
        const float32          alphaY     = static_cast<float32>( hash >> StressTestSceneInternal::kHashHalfBits ) / StressTestSceneInternal::kHashHalfMax;
        const float2&          low        = _settings._characterBlendMinimum;
        const float2&          high       = _settings._characterBlendMaximum;
        AnimationParameterSet& parameters = pAnimator->getParameters();
        (void)parameters.setNumberByName( hashed_string( _settings._characterBlendParameterX.c_str() ), MathUtil::lerp( low._x, high._x, alphaX ) );
        (void)parameters.setNumberByName( hashed_string( _settings._characterBlendParameterY.c_str() ), MathUtil::lerp( low._y, high._y, alphaY ) );
        return true;
    }

    void StressTestScene::spawnCharacterParts( GameObjectManager& objects, uint32 characterIndex, SkeletalMeshComponent* pBody, vector<ComponentHandle>& outListPart ) const
    {
        const uint32 followerCount    = static_cast<uint32>( static_cast<int32>( gv_stressTestCharacterFollowers ) );
        const bool   bWeapon          = gv_stressTestCharacterWeapon != 0;
        const bool   bNothingToAttach = followerCount == 0 && bWeapon == false;
        if ( pBody == nullptr || bNothingToAttach )
            return;
        SkeletalMeshComponent* pDeepest = pBody; // 무기의 리그 대상이 되는 가장 깊은 유닛
        for ( uint32 followerIndex = 0; followerIndex < followerCount; ++followerIndex )
        {
            StringBuilder<constant::buffer::kMax64> nameBuilder;
            nameBuilder.append( "StressTestCharacterPart_" ).append( characterIndex ).append( "_" ).append( followerIndex );
            GameObject*            pPart     = createBenchObject( objects, hashed_string( nameBuilder.c_str(), nameBuilder.size() ) );
            SkeletalMeshComponent* pFollower = ( pPart != nullptr ) ? pPart->addComponent<SkeletalMeshComponent>() : nullptr;
            if ( pFollower == nullptr )
                continue;
            pFollower->setSkeletonPath( _settings._knightSkeleton );
            pFollower->setLeaderPose( pBody );
            outListPart.push_back( pFollower->getHandle() );
            pDeepest = pFollower;
        }
        if ( bWeapon == false )
            return;
        StringBuilder<constant::buffer::kMax64> weaponName;
        weaponName.append( "StressTestCharacterWeapon_" ).append( characterIndex );
        GameObject*            pWeapon     = createBenchObject( objects, hashed_string( weaponName.c_str(), weaponName.size() ) );
        SkeletalMeshComponent* pWeaponUnit = ( pWeapon != nullptr ) ? pWeapon->addComponent<SkeletalMeshComponent>() : nullptr;
        PoseModifierComponent* pWeaponRig  = ( pWeapon != nullptr ) ? pWeapon->addComponent<PoseModifierComponent>() : nullptr;
        if ( pWeaponUnit == nullptr || pWeaponRig == nullptr )
            return;
        pWeaponUnit->setSkeleton( createSingleBoneSkeleton() ); // 리그는 데이터 스켈레톤을 받은 유닛에만 묶인다
        pWeaponRig->setRigPath( _settings._rigWeaponRig );
        pWeaponRig->linkUnit( "Body", pDeepest );
        outListPart.push_back( pWeaponUnit->getHandle() );
    }

    void StressTestScene::spawnCombat()
    {
        Scene* const pScene = ensureBenchScene();
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
            return;
        vector<GameObjectHandle> listObject;
        StressTestCombatComponent::spawnScene( *pScene, _settings, listObject );
        for ( const GameObjectHandle& handle : listObject )
        {
            GameObject* pObject = pScene->getObjectManager()->resolveGameObject( handle );
            Component*  pFirst  = ( pObject != nullptr && pObject->getComponents().empty() == false ) ? pObject->getComponents().front() : nullptr;
            if ( pFirst != nullptr )
                _listBenchExtra.push_back( pFirst->getHandle() );
        }
        spawnLight( pScene, _settings._combatHalfExtent );
        applyFraming( pScene, FramingRows::get()._combat );
        SW_LOG_INFO_ID( "StressTestScene.SceneSetUpCombat", "[Bench] In scene '%#', set up the combat staging (KayKit skeletons, swords, floor).", pScene->getName() );
    }

    void StressTestScene::spawnRagdolls( uint32 ragdollCount )
    {
        Scene* const pScene = ensureBenchScene();
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
            return;
        GameObjectManager* pObjects = pScene->getObjectManager();

        const uint32  columns    = MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( MathUtil::sqrt( static_cast<float32>( ragdollCount ) ) ) );
        const uint32  rows       = ( ragdollCount + columns - 1u ) / columns;
        const float32 spacing    = _settings._characterSpacing;
        const float32 originX    = -0.5f * static_cast<float32>( columns - 1u ) * spacing;
        const float32 halfExtent = MathUtil::max( _settings._characterMinHalfExtent, 0.5f * static_cast<float32>( MathUtil::max( columns, rows ) ) * spacing );

        // 바닥입니다. 래그돌이 쓰러져 닿는 정적 강체이고, 화면에 보이는 면은 spawnGround 가 만듭니다.
        if ( GameObject* pFloor = createBenchObject( *pObjects, hashed_string( "RagdollFloor" ) ) )
        {
            if ( RigidBodyComponent* pBody = pFloor->addComponent<RigidBodyComponent>() )
            {
                PhysicsShapeDesc3D box;
                box._halfExtents   = float3{ halfExtent + spacing, 0.5f, halfExtent + spacing };
                box._localPosition = float3{ 0.0f, -0.5f, halfExtent - spacing };
                pBody->setShape( box );
                pBody->setBodyType( PhysicsBodyType::Static );
                pBody->setLayer( hashed_string( "Static" ) );
                pBody->setMaterial( hashed_string( "Stone" ) );
                _listBenchExtra.push_back( pBody->getHandle() );
            }
        }

        for ( uint32 index = 0; index < ragdollCount; ++index )
        {
            StringBuilder<constant::buffer::kMax64> nameBuilder;
            nameBuilder.append( "StressTestRagdoll_" ).append( index );
            const uint32 gridRow = index / columns;
            const float3 position{ originX + static_cast<float32>( index % columns ) * spacing, 0.0f, static_cast<float32>( gridRow ) * spacing };
            GameObject*  pEnemy = StressTestCombatComponent::spawnEnemy( *pObjects, _settings, hashed_string( nameBuilder.c_str(), nameBuilder.size() ), position );
            if ( RagdollComponent* pRagdoll = pEnemy != nullptr ? pEnemy->getComponent<RagdollComponent>() : nullptr )
            {
                _listRagdoll.push_back( TComponentHandle<RagdollComponent>{ pRagdoll } );
                _listBenchExtra.push_back( pRagdoll->getHandle() );
            }
        }

        spawnLight( pScene, halfExtent );
        spawnGround( pScene, halfExtent );
        _ragdollHalfExtent = halfExtent;
        applyFraming( pScene, FramingRows::get()._ragdoll );
        SW_LOG_INFO_ID( "StressTestScene.ScenePlacedRagdollCrowd", "[Bench] In scene '%#', placed a ragdoll crowd of %# in a %#x%# grid (period %# frames).", pScene->getName(), ragdollCount, columns, rows, static_cast<int32>( gv_stressTestRagdollPeriod ) );
    }

    void StressTestScene::updateRagdollChurn( GameObjectManager* pObjects )
    {
        if ( _listRagdoll.empty() )
            return;
        const uint32 period = static_cast<uint32>( static_cast<int32>( gv_stressTestRagdollPeriod ) );
        const uint32 frame  = _ragdollFrame++;
        if ( frame % kRagdollLogInterval == kRagdollLogInterval - 1u )
        {
            // 상태가 실제로 오가는지 본다(기상이 계속 실패하면 모두 래그돌에 머문다).
            uint32 ragdollCount = 0;
            for ( const TComponentHandle<RagdollComponent>& handle : _listRagdoll )
            {
                const RagdollComponent* pRagdoll = pObjects->resolveComponent( handle );
                ragdollCount += ( pRagdoll != nullptr && pRagdoll->getState() == RagdollState::Ragdoll ) ? 1u : 0u;
            }
            SW_LOG_INFO_ID( "StressTestScene.FrameFallen", "[Bench] frame %# fallen %#/%#", frame + 1u, ragdollCount, static_cast<uint32>( _listRagdoll.size() ) );
        }
        for ( size_t index = 0; index < _listRagdoll.size(); ++index )
        {
            if ( ( frame + static_cast<uint32>( index ) ) % period != 0u )
                continue;
            RagdollComponent* pRagdoll = pObjects->resolveComponent( _listRagdoll[index] );
            if ( pRagdoll == nullptr )
                continue;
            // 서 있으면 쓰러뜨리고, 쓰러져 있으면 일으킨다(물리 자세를 읽기 전이라 실패하면 다음 주기에 다시). 일어나는 중이면 끝날 때까지 둔다.
            if ( pRagdoll->getState() == RagdollState::Animated )
                pRagdoll->startRagdoll( float3{}, nullopt ); // 충격량 없이 쓰러진다
            else if ( pRagdoll->getState() == RagdollState::Ragdoll )
                (void)pRagdoll->startGetUp();
        }
    }

    void StressTestScene::spawnFaces( uint32 faceCount )
    {
        Scene* const pScene = ensureBenchScene();
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
            return;
        GameObjectManager* pObjects = pScene->getObjectManager();
        // 머리는 원점에 서서 +Z 방향을 봅니다. 카메라(-Z 쪽)를 보도록 돌리고, 눈은 카메라 높이의 앞쪽 지점을 바라봅니다.
        const float32 origin = -0.5f * static_cast<float32>( faceCount - 1 ) * _settings._faceSpacing;
        const float3  lookAt{ 0.0f, _settings._faceHeight, -computeFaceCameraDistance( faceCount ) };
        for ( uint32 index = 0; index < faceCount; ++index )
        {
            StringBuilder<constant::buffer::kMax64> nameBuilder;
            nameBuilder.append( "StressTestFace_" ).append( index );
            GameObject* pObject = createBenchObject( *pObjects, hashed_string( nameBuilder.c_str(), nameBuilder.size() ) );
            if ( pObject == nullptr )
                continue;
            SkeletalMeshComponent* pMesh = pObject->addComponent<SkeletalMeshComponent>();
            if ( pMesh == nullptr )
                continue;
            pMesh->setMeshID( _settings._faceMesh );
            pMesh->setSkeletonPath( _settings._faceSkeleton );
            pMesh->resolveRenderAssets();
            pMesh->setLocalPosition( float3{ origin + static_cast<float32>( index ) * _settings._faceSpacing, 0.0f, 0.0f } );
            pMesh->setLocalRotation( float3{ 0.0f, MathUtil::kPi, 0.0f } );
            const bool bTalkClip = ( index % 2 ) == 0;
            if ( bTalkClip )
            {
                SkeletalAnimatorComponent* pAnimator = pObject->addComponent<SkeletalAnimatorComponent>();
                if ( pAnimator != nullptr )
                {
                    pAnimator->setAnimationSetPath( _settings._faceClips.c_str() );
                    pAnimator->setInitialState( _settings._faceTalkClip.c_str() );
                }
            }
            FacialAnimationComponent* pFace = pObject->addComponent<FacialAnimationComponent>();
            if ( pFace == nullptr )
                continue;
            pFace->setFacialRigPath( _settings._faceRig.c_str() );
            pFace->setLookAtTarget( lookAt );
            if ( bTalkClip )
                (void)pFace->setExpressionWeight( hashed_string( _settings._faceExpression.c_str() ), _settings._faceExpressionWeight );
            else if ( pFace->speak( _settings._faceVoice.getAssetID() ) )
                _listSpeakingFace.push_back( TComponentHandle<FacialAnimationComponent>{ pFace } );
            _listBenchExtra.push_back( pMesh->getHandle() );
        }

        spawnLight( pScene, _settings._faceLightHalfExtent );
        applyFraming( pScene, FramingRows::get()._face );
        SW_LOG_INFO_ID( "StressTestScene.SceneSpawnedTestHeads", "[Bench] In scene '%#', spawned %# test heads (%#).", pScene->getName(), faceCount, _settings._faceMesh.c_str() );
    }

    void StressTestScene::updateFaces( GameObjectManager* pObjects )
    {
        for ( const TComponentHandle<FacialAnimationComponent>& handle : _listSpeakingFace )
        {
            FacialAnimationComponent* pFace = pObjects->resolveComponent( handle );
            if ( pFace != nullptr && pFace->isSpeaking() == false )
                (void)pFace->speak( _settings._faceVoice.getAssetID() ); // 목록에는 한 번 말한 얼굴만 있다
        }
    }

    float32 StressTestScene::computeFaceCameraDistance( uint32 faceCount ) const
    {
        // 머리 줄(폭과 여유)이 화면 폭을 채우는 거리입니다. 기본 카메라 시야각과 16:9 비율에서 측정한 근삿값입니다.
        const float32 rowWidth = static_cast<float32>( MathUtil::max( faceCount, 1u ) ) * _settings._faceSpacing;
        return MathUtil::max( _settings._faceCameraMinDistance, rowWidth * _settings._faceCameraWidthMargin );
    }

    void StressTestScene::frameFaceCameras( Scene* pScene )
    {
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
            return;
        const float32 distance = computeFaceCameraDistance( static_cast<uint32>( MathUtil::max( static_cast<int32>( gv_stressTestFaces ), 1 ) ) );
        for ( CameraComponent* pCamera : StressTestSceneInternal::collectFramedCameras( *pScene->getObjectManager() ) )
        {
            pCamera->setLocalPosition( float3{ 0.0f, _settings._faceHeight, -distance } );
            pCamera->lookAt( float3{ 0.0f, _settings._faceHeight, 0.0f } );
        }
    }

    void StressTestScene::frameCharacterCameras( Scene* pScene, float32 halfExtent, float32 depth ) const
    {
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
            return;
        // 캐릭터 키(~2 m)가 화면을 채우도록 허리 높이를 본다. 큐브 격자 맞춤(frameOneCamera)은 바닥 높이 원점을 본다.
        // 격자(`-gv_stressTestCharacterColumns`)로 배치했다면 앞 위쪽에서 격자 가운데를 내려다봅니다. 앞줄은 크고 뒷줄은 작게 보입니다.
        for ( CameraComponent* pCamera : StressTestSceneInternal::collectFramedCameras( *pScene->getObjectManager() ) )
        {
            const float32 distance = StressTestSceneInternal::computeFitDistance( pCamera->getFieldOfViewY(), halfExtent * _settings._characterFrameMargin, halfExtent * StressTestSceneInternal::kFitFallbackScale );
            if ( depth <= 0.0f )
            {
                pCamera->setLocalPosition( float3{ 0.0f, _settings._characterEyeHeight, -distance } );
                pCamera->lookAt( float3{ 0.0f, _settings._characterLookHeight, 0.0f } );
                continue;
            }
            pCamera->setLocalPosition( float3{ 0.0f, _settings._crowdEyeHeightRatio * distance, -distance * _settings._crowdBackRatio } );
            pCamera->setFarPlane( MathUtil::max( pCamera->getFarPlane(), ( distance + depth ) * 2.0f ) );
            pCamera->lookAt( float3{ 0.0f, _settings._characterLookHeight, depth * _settings._crowdLookDepthRatio } );
        }
    }

    MeshComponent* StressTestScene::spawnCube( GameObjectManager* pObjects, Material* pSceneMaterial, uint32 index, uint32 side, float32 origin )
    {
        if ( pObjects == nullptr || _listMeshVariant.empty() )
            return nullptr;

        StringBuilder<constant::buffer::kMax64> nameBuilder;
        nameBuilder.append( "StressTestMesh_" ).append( index );

        GameObject* pObject = createBenchObject( *pObjects, hashed_string( nameBuilder.c_str(), nameBuilder.size() ) );
        if ( pObject == nullptr )
            return nullptr;
        MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
        if ( pMesh == nullptr )
            return nullptr;

        const uint32       col     = index % side;
        const uint32       row     = index / side;
        const MeshVariant& variant = _listMeshVariant[index % static_cast<uint32>( _listMeshVariant.size() )];
        pMesh->setMesh( variant._mesh );
        // 기본 머티리얼은 씬 로드 경로(bindSceneMeshDefaults)에서만 붙습니다.
        // createScene 으로 직접 만든 씬은 그 단계를 거치지 않으므로 여기서 붙여 줍니다.
        // 붙이지 않으면 배치는 만들어져도 화면에는 아무것도 나오지 않습니다. 스캔 소품은 자기 머티리얼 경로입니다.
        if ( variant._materialPath.empty() == false )
            pMesh->setMaterialPath( variant._materialPath );
        else if ( pSceneMaterial != nullptr )
            pMesh->setMaterial( pSceneMaterial );
        // 격자를 원점 기준으로 X/Z 양쪽에 펼칩니다. 카메라를 정면에서 뒤로 빼면 전부 화면에 들어옵니다.
        const float3 position{ origin + static_cast<float32>( col ) * _settings._cubeSpacing, 0.0f, origin + static_cast<float32>( row ) * _settings._cubeSpacing };
        pMesh->setLocalPosition( position );

        // GPU 가 이 큐브를 돌립니다. 시드가 각속도와 방향을 정하므로 큐브마다 속도가 다릅니다.
        // 0 은 "돌리지 않음"이라서 인덱스에 1 을 더합니다. CPU 는 회전을 계산하지 않습니다.
        // `-gv_stressTestAnimate=0` 이면 시드를 주지 않습니다. 각도가 벽시계 시간에서 나오기 때문에 같은 프레임을
        // 찍어도 이미지가 달라지므로, 픽셀 비교 검증에는 멈춰 있는 격자가 필요합니다.
        if ( gv_stressTestAnimate != 0 )
            pMesh->setGPUSpinSeed( index + 1u );
        pMesh->setVisible( true );

        const bool bNameplate     = attachNameplate( *pObject, index );
        const bool bNeedsUIMarker = bNameplate == false && gv_stressTestUiMarkers > 0 && index < static_cast<uint32>( gv_stressTestUiMarkers );
        if ( bNeedsUIMarker )
        {
            WidgetComponent* pMarker = pObject->addComponent<WidgetComponent>();
            if ( pMarker != nullptr )
            {
                unique_ptr<TextWidget> number = make_unique<TextWidget>();
                number->setText( to_string( StressTestSceneInternal::kMarkerNumberBase + index % StressTestSceneInternal::kMarkerNumberSpan ) );
                pMarker->setSpace( WidgetSpace::Screen );
                pMarker->setWorldOffset( float3{ 0.0f, _settings._markerHeight, 0.0f } );
                pMarker->setContent( std::move( number ) );
            }
        }

        // 틱 무버입니다. 첫 번째 무버만 틱 안에서 위치와 스케일을 씁니다(게임플레이의 일반적인 패턴). 나머지는 틱만 실행되어,
        // 한 오브젝트에 틱 컴포넌트가 여럿일 때의 디스패치 비용을 측정합니다.
        const int32  moverCount  = gv_stressTestTickMovers;
        const uint32 movePercent = static_cast<uint32>( static_cast<int32>( gv_stressTestMovePercent ) );
        for ( int32 moverIndex = 0; moverIndex < moverCount; ++moverIndex )
        {
            StressTestMoverComponent* pMover = pObject->addComponent<StressTestMoverComponent>();
            if ( pMover == nullptr )
                break;
            pMover->setTarget( pMesh, position, static_cast<float32>( index ) * _settings._wavePhaseStep.radians(), _settings,
                               moverIndex == 0 && gv_stressTestAnimate != 0 && StressTestSceneInternal::isWithinPercent( index, movePercent ) );
        }
        return pMesh;
    }

    void StressTestScene::updateSpawnChurn( GameObjectManager* pObjects, Scene* pScene )
    {
        const uint32 churnCount      = static_cast<uint32>( static_cast<int32>( gv_stressTestSpawnChurn ) );
        const bool   bNothingToChurn = churnCount == 0 || pObjects == nullptr || pScene == nullptr;
        if ( bNothingToChurn )
            return;

        _prefabField.churn( *pObjects, churnCount );
        const uint32 characterCount = static_cast<uint32>( _listCharacter.size() );
        for ( uint32 step = 0; step < MathUtil::min( churnCount, characterCount ); ++step )
        {
            BenchCharacter& character = _listCharacter[_characterChurnCursor];
            (void)destroyCharacter( *pObjects, character );
            (void)spawnCharacter( *pObjects, _characterChurnCursor, character ); // 지면 까닭을 남겼다 — 그 로그가 시나리오를 떨어뜨린다
            _characterChurnCursor = ( _characterChurnCursor + 1 ) % characterCount;
        }

        const uint32 cubeCount = static_cast<uint32>( _listBenchMesh.size() );
        if ( cubeCount == 0 )
            return;
        const uint32  side   = MathUtil::max( _benchGridSide, 1u );
        const float32 origin = -0.5f * static_cast<float32>( side - 1 ) * _settings._cubeSpacing;
        for ( uint32 step = 0; step < churnCount; ++step )
        {
            const uint32 index = _churnCursor;
            _churnCursor       = ( _churnCursor + 1 ) % cubeCount;
            // 지우고 같은 위치에 새로 만듭니다. 이름도 같습니다(총알처럼 같은 이름으로 반복해서 만드는 패턴입니다). 죽은 오브젝트는 아직 지연 파괴 목록에
            // 있지만, 이름은 비어 있는 것으로 봅니다.
            if ( Component* pOld = pObjects->resolveComponent( _listBenchMesh[index] ) )
                pObjects->destroyGameObject( &pOld->getOwner() );
            MeshComponent* pMesh  = spawnCube( pObjects, pScene->getMaterial(), index, side, origin );
            _listBenchMesh[index] = TComponentHandle<MeshComponent>{ pMesh };
        }
    }

    void StressTestScene::updateAppearanceChurn( GameObjectManager* pObjects )
    {
        // 씨앗 수 — 마을 사람 프리셋은 머리 셋 × 옷 둘이라 여덟이면 차림이 모두 나오고 되풀이된다(캐시 적중).
        constexpr uint32 kAppearanceChurnSeeds = 8;
        const uint32     every                 = static_cast<uint32>( gv_stressTestAppearanceChurn );
        if ( every == 0 || pObjects == nullptr )
            return;
        ++_appearanceChurnFrame;
        if ( ( _appearanceChurnFrame % every ) != 0 )
            return;
        const uint64 round = _appearanceChurnFrame / every;
        for ( size_t index = 0; index < _listCharacter.size(); ++index )
        {
            Component*                    pComponent  = pObjects->resolveComponent( _listCharacter[index]._body );
            CharacterAppearanceComponent* pAppearance = pComponent != nullptr ? pComponent->getOwner().getComponent<CharacterAppearanceComponent>() : nullptr;
            if ( pAppearance == nullptr )
                continue; // 외형 없는 프리팹
            const uint32 seed = static_cast<uint32>( ( index + round ) % kAppearanceChurnSeeds );
            pAppearance->setPreset( hashed_string( pAppearance->getPresetID() ), seed );
        }
    }

    SRGBColor StressTestScene::makeBenchColor( uint32 index )
    {
        // 결정적 해시를 씁니다. 실행마다 같은 이미지가 나와야 스크린샷 비교가 의미를 갖습니다.
        uint32 hash = index * StressTestSceneInternal::kIndexHashMultiplier;
        hash ^= hash >> 15;
        const float32 r = unorm8::fromRaw( static_cast<uint8>( ( hash >> 0 ) & 0xFFu ) ).toFloat();
        const float32 g = unorm8::fromRaw( static_cast<uint8>( ( hash >> 8 ) & 0xFFu ) ).toFloat();
        const float32 b = unorm8::fromRaw( static_cast<uint8>( ( hash >> 16 ) & 0xFFu ) ).toFloat();
        // 너무 어두우면 조명을 확인하기 어려우므로 아래쪽 값을 끌어올립니다.
        return SRGBColor{ StressTestSceneInternal::kBenchColorFloor + r * StressTestSceneInternal::kBenchColorSpan, StressTestSceneInternal::kBenchColorFloor + g * StressTestSceneInternal::kBenchColorSpan, StressTestSceneInternal::kBenchColorFloor + b * StressTestSceneInternal::kBenchColorSpan, 1.0f };
    }

    bool StressTestScene::isBenchTransparent( uint32 index, uint32 percent )
    {
        if ( percent == 0 )
            return false;
        // 격자 위치와 무관하게 흩어져야 합니다. 인덱스를 그대로 나누면 줄 단위로 뭉칩니다.
        uint32 hash = index * StressTestSceneInternal::kHashPrimeA;
        hash ^= hash >> 13;
        hash *= StressTestSceneInternal::kHashPrimeB;
        hash ^= hash >> 16;
        return StressTestSceneInternal::isWithinPercent( hash, percent );
    }

    float32 StressTestScene::computeHalfExtentOf( uint32 side, float32 spacing )
    {
        return 0.5f * static_cast<float32>( side ) * spacing;
    }

    void StressTestScene::spawnLight( Scene* pScene, float32 halfExtent )
    {
        if ( pScene == nullptr )
            return;
        GameObjectManager* pObjects = pScene->getObjectManager();
        if ( pObjects == nullptr )
            return;

        // 벤치 스위치를 겹치면 여러 번 불린다. 주광은 하나만 두고 그림자 범위만 새로 맞춘다(despawn 은 핸들 하나만 지운다).
        DirectionalLightComponent* pLight = pObjects->resolveComponent( _keyLight );
        if ( pLight == nullptr )
        {
            GameObject* pLightObject = createBenchObject( *pObjects, hashed_string( "StressTestKeyLight" ) );
            if ( pLightObject == nullptr )
                return;
            pLight = pLightObject->addComponent<DirectionalLightComponent>();
            if ( pLight == nullptr )
                return;
            _keyLight = TComponentHandle<DirectionalLightComponent>{ pLight };
        }

        // 그림자 볼륨은 씬을 덮어야 한다. 엔진 기본값은 2 유닛이라 142 유닛 격자에서는
        // 그림자가 원점 근처 몇 개에만 걸린다.
        pLight->setLocalLightDirection( DirectionalLightComponent::kSlantedKeyDirection ); // 측정 기준 그림과 같은 방향
        pLight->setShadowExtent( halfExtent * _settings._shadowExtentRatio );
        pLight->setShadowDistance( halfExtent * _settings._shadowDistanceRatio );
        pLight->setCastShadows( true );
        pLight->setIntensity( _settings._keyLightIntensity );

        SW_LOG_INFO_ID( "StressTestScene.CreatedMainLightShadow", "[Bench] Created the main light (shadow volume radius %#).", static_cast<int32>( halfExtent * _settings._shadowExtentRatio ) );
    }

    void StressTestScene::spawnBenchLights( Scene* pScene, float32 halfExtent )
    {
        const int32 lightCount = gv_stressTestLights;
        if ( pScene == nullptr || lightCount <= 0 )
            return;
        GameObjectManager* pObjects = pScene->getObjectManager();
        if ( pObjects == nullptr )
            return;

        // 반경은 비용을 정하는 값입니다. 기본값은 격자 간격의 몇 배로 두어 한 픽셀에 라이트가
        // 여럿 닿게 합니다. 그래야 루프가 실제로 돌아서 라이트 수에 따른 비용을 측정할 수 있습니다.
        const float32 lightRadius = gv_stressTestLightRadius;
        const float32 radius      = ( lightRadius > 0.0f ) ? lightRadius : ( _settings._cubeSpacing * _settings._lightRadiusSpacingRatio );

        for ( int32 lightIndex = 0; lightIndex < lightCount; ++lightIndex )
        {
            // 결정적 해시를 씁니다. 실행마다 같은 위치에 놓여야 스크린샷 비교가 성립합니다.
            uint32 hash = static_cast<uint32>( lightIndex ) * StressTestSceneInternal::kIndexHashMultiplier;
            hash ^= hash >> 15;
            hash *= StressTestSceneInternal::kHashPrimeA;
            hash ^= hash >> 13;

            const float32 unitX = static_cast<float32>( ( hash >> 0 ) & StressTestSceneInternal::kScatterAxisMask ) / StressTestSceneInternal::kScatterAxisMax;
            const float32 unitY = static_cast<float32>( ( hash >> 10 ) & StressTestSceneInternal::kScatterAxisMask ) / StressTestSceneInternal::kScatterAxisMax;
            const float32 unitZ = static_cast<float32>( ( hash >> 20 ) & StressTestSceneInternal::kScatterAxisMask ) / StressTestSceneInternal::kScatterAxisMax;

            const float3    position{ ( unitX * 2.0f - 1.0f ) * halfExtent,
                                      _settings._lightMinHeight + unitY * _settings._lightHeightRange,
                                      ( unitZ * 2.0f - 1.0f ) * halfExtent };
            const SRGBColor color{ StressTestSceneInternal::kScatterColorFloor + unitZ * StressTestSceneInternal::kScatterColorSpan, StressTestSceneInternal::kScatterColorFloor + unitX * StressTestSceneInternal::kScatterColorSpan, StressTestSceneInternal::kScatterColorFloor + unitY * StressTestSceneInternal::kScatterColorSpan };

            GameObject* pLightObject = createBenchObject( *pObjects, hashed_string( "StressTestLight" ) );
            if ( pLightObject == nullptr )
                continue;

            // 홀수 번째는 스포트라이트입니다. 점광만 두면 원뿔 감쇠 분기가 한 번도 실행되지 않습니다.
            if ( ( lightIndex & 1 ) != 0 )
            {
                SpotLightComponent* pSpot = pLightObject->addComponent<SpotLightComponent>();
                if ( pSpot == nullptr )
                    continue;
                pSpot->setColor( color );
                pSpot->setIntensity( _settings._spotLightIntensity );
                pSpot->setRadius( radius );
                pSpot->setOuterConeAngle( _settings._spotOuterConeAngle.radians() );
                pSpot->setInnerConeAngle( _settings._spotInnerConeAngle.radians() );
                pSpot->setLocalPosition( position );
                pSpot->setLocalLightDirection( float3::Down );
                _listBenchExtra.push_back( pSpot->getHandle() );
                continue;
            }

            PointLightComponent* pPoint = pLightObject->addComponent<PointLightComponent>();
            if ( pPoint == nullptr )
                continue;
            pPoint->setColor( color );
            pPoint->setIntensity( _settings._pointLightIntensity );
            pPoint->setRadius( radius );
            pPoint->setLocalPosition( position );
            _listBenchExtra.push_back( pPoint->getHandle() );
        }

        SW_LOG_INFO_ID( "StressTestScene.ScatteredLightsRadiusHalf", "[Bench] Scattered %# lights (radius %#, half are spot lights). Change the radius with -gv_stressTestLightRadius.",
                        lightCount, static_cast<int32>( radius ) );
    }

    void StressTestScene::spawnGround( Scene* pScene, float32 halfExtent )
    {
        if ( pScene == nullptr || gv_stressTestGround == 0 )
            return;
        GameObjectManager* pObjects = pScene->getObjectManager();
        if ( pObjects == nullptr )
            return;

        GameObject* pGroundObject = createBenchObject( *pObjects, hashed_string( "StressTestGround" ) );
        if ( pGroundObject == nullptr )
            return;
        MeshComponent* pMesh = pGroundObject->addComponent<MeshComponent>();
        if ( pMesh == nullptr )
            return;

        // 격자보다 넉넉히 크게 만듭니다. 그림자 볼륨 가장자리가 화면 안에 들어오면 "그림자가 잘렸다" 고 오해하기 때문입니다.
        const float32 size = halfExtent * _settings._groundSizeRatio;
        pMesh->setMesh( PrimitiveMeshBuilder::createBuiltinPlane( _settings._groundSegmentCount ) );
        pMesh->setLocalScale( float3{ size, 1.0f, size } );
        // 평면의 면은 로컬 y = 0 입니다. 큐브 아랫면(-0.5)보다 조금 더 아래로 내립니다.
        pMesh->setLocalPosition( float3{ 0.0f, _settings._groundHeight, 0.0f } );
        pMesh->setVisible( true );
        _listBenchExtra.push_back( pMesh->getHandle() );

        SW_LOG_INFO_ID( "StressTestScene.LaidFloorPlaneSide", "[Bench] Laid the floor plane (side %#).", static_cast<int32>( size ) );
    }

    void StressTestScene::spawnBenchViews( Scene* pScene, float32 halfExtent )
    {
        if ( pScene == nullptr || gv_stressTestViews <= 0 )
            return;
        GameObjectManager* pObjects = pScene->getObjectManager();
        if ( pObjects == nullptr )
            return;
        // 격자 둘레의 원 위에서 가운데를 내려다봅니다. 뷰마다 다른 쪽을 보므로 컬링 결과가 서로 다릅니다.
        const uint32 viewCount = static_cast<uint32>( gv_stressTestViews );
        for ( uint32 viewIndex = 0; viewIndex < viewCount; ++viewIndex )
        {
            StringBuilder<constant::buffer::kMax64> name;
            name.appendFormat( "StressTestView%#", viewIndex );
            GameObject*      pObject = createBenchObject( *pObjects, hashed_string( name.c_str(), name.size() ) );
            CameraComponent* pCamera = pObject != nullptr ? pObject->addComponent<CameraComponent>() : nullptr;
            if ( pCamera == nullptr )
                continue;
            StringBuilder<constant::buffer::kMax64> texture;
            texture.appendFormat( "rendertarget/bench_view%#", viewIndex );
            CameraRenderOutput output;
            output._target              = CameraOutputTarget::RenderTexture;
            output._renderTexture       = hashed_string( texture.c_str() );
            output._renderTextureWidth  = _settings._viewTextureSize;
            output._renderTextureHeight = _settings._viewTextureSize;
            pCamera->setRole( CameraRole::Capture );
            const float32 angle = 2.0f * MathUtil::kPi * static_cast<float32>( viewIndex ) / static_cast<float32>( viewCount );
            pCamera->setLocalPosition( float3{ MathUtil::cos( angle ) * halfExtent * _settings._viewRadiusRatio, halfExtent * _settings._viewHeightRatio,
                                               MathUtil::sin( angle ) * halfExtent * _settings._viewRadiusRatio } );
            pCamera->setFarPlane( MathUtil::max( pCamera->getFarPlane(), halfExtent * _settings._viewFarRatio ) );
            pCamera->lookAt( float3{ 0.0f, 0.0f, 0.0f } );
            pCamera->setRenderOutput( output );
            _listBenchExtra.push_back( pCamera->getHandle() );
        }
        SW_LOG_INFO_ID( "StressTestScene.PlacedCaptureCamerasRender", "[Bench] Placed %# capture cameras (render texture %#^2) around the grid.", viewCount, _settings._viewTextureSize );
    }

    void StressTestScene::frameCameras( Scene* pScene, uint32 side, float32 spacing )
    {
        if ( pScene == nullptr )
            return;
        GameObjectManager* pObjects = pScene->getObjectManager();
        if ( pObjects == nullptr )
            return;

        // 씬의 모든 카메라를 맞춘다. 에디터 씬 뷰는 게임 카메라가 아니라 에디터 카메라로
        // 그리므로(App::getSceneViewCamera), 게임 카메라만 옮기면 씬 뷰에서는 아무것도 안 보인다.
        for ( CameraComponent* pCam : StressTestSceneInternal::collectFramedCameras( *pObjects ) )
        {
            frameOneCamera( pCam, side, spacing );
        }
    }

    void StressTestScene::frameOneCamera( CameraComponent* pCamera, uint32 side, float32 spacing ) const
    {
        if ( pCamera == nullptr )
            return;

        // 격자 한 변의 절반이 시야각 안에 들어오는 거리까지 카메라를 뒤로 뺍니다. 기본 카메라는 (0, 1.2, 3.2) 라서
        // 큐브 5000개(71x71 = 140 유닛)를 놓으면 화면에 몇 개밖에 걸리지 않습니다. 그러면 드로우는 실행되지만
        // 눈으로 확인할 수가 없습니다.
        const float32 halfExtent = computeHalfExtentOf( side, spacing );
        const float32 distance   = StressTestSceneInternal::computeFitDistance( pCamera->getFieldOfViewY(), halfExtent, halfExtent * 2.0f );

        // 격자는 카메라 축(Z)으로도 ±halfExtent 만큼 펼쳐져 있습니다. 중심까지의 거리만 쓰면 가까운 쪽이
        // 화면을 넘치고, 깊이까지 다 빼면 격자가 점처럼 작아집니다. 그래서 깊이의 절반만 더합니다.
        // 높이는 낮게 둡니다. 높이 올려 내려다보면 격자가 화면 아래쪽으로 쏠립니다.
        const float32 height = halfExtent * _settings._cameraHeightRatio;
        pCamera->setLocalPosition( float3{ 0.0f, height, -( distance + halfExtent * 0.5f ) } );
        pCamera->setFarPlane( MathUtil::max( pCamera->getFarPlane(), ( halfExtent + distance ) * StressTestSceneInternal::kFarPlaneMargin ) );
        pCamera->lookAt( float3{ 0.0f, 0.0f, 0.0f } );

        SW_LOG_INFO_ID( "StressTestScene.MovedCameraFitGrid", "[Bench] Moved camera '%#' to fit the grid (radius %#) at z=%#.",
                        pCamera->getComponentName().c_str(), static_cast<int32>( halfExtent ),
                        static_cast<int32>( -( distance + halfExtent * 0.5f ) ) );
    }

    void StressTestScene::refreshFraming()
    {
        Scene* const pScene = game::ActiveSceneUtil::findActiveScene();
        if ( pScene == nullptr )
            return;
        applyFraming( pScene, *_pFraming );
    }

    uint32 StressTestScene::getCameraSerial( const Scene* pScene )
    {
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
            return 0;
        return pScene->getObjectManager()->getCameraRegistry().getRegistrySerial();
    }

    StressTestScene::FramingInput StressTestScene::captureFramingInput( const Scene* pScene ) const
    {
        // 모드마다 그 맞춤 함수가 읽는 값만 채웁니다(나머지는 0). 새 입력을 읽게 되면 FramingInput 에 필드를 더하고 여기서 채웁니다.
        FramingInput input;
        input.mode         = FramingRows::getOrder( *_pFraming );
        input.cameraSerial = getCameraSerial( pScene );
        _pFraming->_pCapture( *this, input );
        return input;
    }

    void StressTestScene::applyFraming( Scene* pScene, const FramingOps& requested )
    {
        if ( FramingRows::getOrder( requested ) > FramingRows::getOrder( *_pFraming ) )
            _pFraming = &requested;
        _framedInput = captureFramingInput( pScene );
        _pFraming->_pFrame( *this, pScene );
    }

    void StressTestScene::update( GameSeconds deltaTime )
    {
        _benchElapsed += deltaTime.count();

        // 에디터 뷰포트 카메라는 게임 onInitialize 보다 늦게 만들어진다. 한 번만 다시 맞춘다.
        if ( _bRefreshedCameras == SW_FALSE && _benchElapsed > _settings._cameraRefreshDelay.toSecondsFloat32() )
        {
            _bRefreshedCameras = SW_TRUE;
            refreshFraming();
        }

        // 큐브는 씬이 소유합니다. 여기에는 핸들만 있으므로 씬이 통째로 바뀌어도(상태 복원) 해제된 주소를
        // 건드릴 수 없습니다. 핸들로 찾은 결과가 nullptr 이면 그 큐브는 이미 없는 것입니다.
        Scene* const       pScene   = game::ActiveSceneUtil::findActiveScene();
        GameObjectManager* pObjects = ( pScene != nullptr ) ? pScene->getObjectManager() : nullptr;
        if ( pObjects == nullptr )
            return;

        // 시나리오가 `-gv_stressTest…` 를 도중에 바꾸면 카메라가 따라간다. 맞춤은 장면을 세울 때와 지연 뒤 두 번뿐이라 늦은 변경이 반영되지 않았다.
        if ( captureFramingInput( pScene ) != _framedInput )
            applyFraming( pScene, *_pFraming );

        updateProbes( pObjects );
        updateMaterialChurn( pObjects );
        updateSpawnChurn( pObjects, pScene );
        updateAppearanceChurn( pObjects );
        updateRigCharacters( pObjects );
        updateRagdollChurn( pObjects );
        updateFaces( pObjects );

        // 멈춰 둔 격자는 프레임마다 같은 이미지가 나옵니다. 픽셀 비교 검증의 전제입니다.
        // 회전(컴퓨트)만 끄고 이 사인파를 남기면 여전히 흔들립니다.
        if ( gv_stressTestAnimate == 0 )
            return;

        // 쓰기를 모아서 배치로 넘깁니다(유니티의 IJobParallelForTransform 에 해당합니다). 주의: 큐브마다 핸들로 대상을 찾고
        // 세터 둘을 부르면 세터 하나에 약 24ns, 8000개면 프레임당 약 380µs 가 들어 게임 스레드에서 가장 큰 항목이 됩니다.
        // 배치는 핸들 해석, 필드 쓰기, 더티 표시를 워커에 나눠 맡기고 세대를 한 번만 올립니다.
        const uint32  count       = _listInstanceBatch.empty() ? static_cast<uint32>( _listBenchMesh.size() ) : _instanceCubeCount;
        const uint32  side        = MathUtil::max( _benchGridSide, 1u );
        const float32 origin      = -0.5f * static_cast<float32>( side - 1 ) * _settings._cubeSpacing;
        const uint32  movePercent = static_cast<uint32>( static_cast<int32>( gv_stressTestMovePercent ) );
        if ( _listInstanceBatch.empty() == false )
        {
            // 인스턴스 배치에는 씬 컴포넌트도 배치 쓰기도 없습니다. 월드 행렬을 항목에 바로 적습니다(언리얼의 ISM 에 해당합니다). 회전은
            // 컴포넌트 경로와 같이 GPU 가 시드로 만듭니다.
            const uint32 variantCount = static_cast<uint32>( _listInstanceBatch.size() );
            for ( uint32 index = 0; index < count; ++index )
            {
                if ( StressTestSceneInternal::isWithinPercent( index, movePercent ) == false )
                    continue;
                const float32 phase = static_cast<float32>( index ) * _settings._wavePhaseStep.radians();
                const float32 wave  = MathUtil::sin( _benchElapsed + phase );
                const uint32  row   = index / side;
                const float3  position{ origin + static_cast<float32>( index % side ) * _settings._cubeSpacing,
                                        wave * _settings._waveHeight,
                                        origin + static_cast<float32>( row ) * _settings._cubeSpacing };
                const float32 scale = _settings._waveScaleMin + _settings._waveScaleRange * MathUtil::abs( wave );
                _listInstanceBatch[index % variantCount]->setWorld(
                    index / variantCount, float4x4::makeTrs( position, float3{ 0.0f, 0.0f, 0.0f }, float3{ scale, scale, scale } ) );
            }
            return;
        }
        // 틱 무버가 있으면 큐브가 틱 안에서 스스로 위치를 씁니다. 여기서 또 쓰면 두 번 쓰게 됩니다.
        if ( gv_stressTestTickMovers > 0 )
            return;
        _listTransformWrite.clear();
        _listTransformWrite.reserve( count );
        for ( uint32 index = 0; index < count; ++index )
        {
            // 일부만 움직이는 씬입니다. 나머지는 쓰기 목록에 아예 넣지 않습니다(실제 게임에서 움직이지 않는 물체가 그렇습니다).
            if ( StressTestSceneInternal::isWithinPercent( index, movePercent ) == false )
                continue;
            // 인덱스마다 위상을 어긋나게 해서 전부 같은 값이 되지 않도록 합니다. 전부 같으면
            // 배치 키는 물론 트랜스폼까지 동일해져서 실제와 다른(너무 좋은) 결과가 나옵니다.
            const float32 phase = static_cast<float32>( index ) * _settings._wavePhaseStep.radians();
            const float32 wave  = MathUtil::sin( _benchElapsed + phase );

            // 격자 위치는 생성할 때와 같은 식으로 계산합니다. 핸들로 대상을 찾아 읽지 않습니다(그 읽기가 배치 쓰기 비용의 3분의 1 정도입니다).
            _listTransformWrite.emplace_back();
            SceneTransformWrite& write = _listTransformWrite.back();
            write._handle              = _listBenchMesh[index].untyped();
            const uint32 row           = index / side;
            write.setValue( SceneTransformPage::LocalValueBit::Position, float3{ origin + static_cast<float32>( index % side ) * _settings._cubeSpacing,
                                                                                 wave * _settings._waveHeight,
                                                                                 origin + static_cast<float32>( row ) * _settings._cubeSpacing } );
            // 회전은 컴퓨트가 만듭니다(instance_animation.hlsl). 시드 해시가 인스턴스마다 속도와 방향을 다르게 정해 줍니다
            // (속도가 하나면 큐브가 몇천 개여도 한 덩어리처럼 보입니다). CPU 가 여기서 회전을 다시 쓰면 GPU 가 쓴 값을
            // 다음 업로드가 덮어써서 다시 균일해집니다. 그래서 회전은 CPU 가 건드리지 않습니다.

            // 스케일도 흔듭니다. 위치와 회전만 바꾸면 월드 행렬의 회전과 이동 성분만 갱신되므로
            // 스케일 경로(와 바운드 반지름을 쓰는 컬링)가 검증되지 않습니다.
            const float32 scale = _settings._waveScaleMin + _settings._waveScaleRange * MathUtil::abs( wave );
            write.setValue( SceneTransformPage::LocalValueBit::Scale, float3{ scale, scale, scale } );
        }
        pObjects->applyTransformBatch( _listTransformWrite.data(), static_cast<uint32>( _listTransformWrite.size() ) );
    }

    void StressTestScene::releaseChurnInstance( const MaterialInstance* pInstance )
    {
        if ( pInstance == nullptr )
            return;
        for ( size_t slot = 0; slot < _listChurnInstance.size(); ++slot )
        {
            if ( _listChurnInstance[slot].get() != pInstance )
                continue;
            // swap-and-pop 으로 지웁니다. 무작위로 고르는 목록이라 순서는 의미가 없습니다.
            VectorUtil::removeAtSwap( _listChurnInstance, slot );
            return;
        }
    }

    void StressTestScene::churnInstanceValue( MaterialInstance* pInstance )
    {
        if ( pInstance == nullptr )
            return;

        if ( ( _churnRandom.nextUint() & 1u ) != 0u )
        {
            // 알파는 부모를 따라갑니다. 유리 머티리얼의 알파를 1 로 올리면 투명 경로가 이미지에서
            // 사라져서, 값을 흔든다는 사실 자체가 검증을 망가뜨립니다.
            const SRGBColor tint   = makeBenchColor( _churnRandom.nextUint() );
            const bool      bGlass = ( pInstance->getParent() != nullptr ) && ( pInstance->getParent() == _glassMaterial.get() );
            const float32   alpha  = bGlass ? ( StressTestSceneInternal::kGlassAlphaFloor + StressTestSceneInternal::kGlassAlphaSpan * static_cast<float32>( _churnRandom.nextUint() & 0xFFu ) / StressTestSceneInternal::kByteMax ) : 1.0f;
            pInstance->setLinearColorParameter( kMaterialStandardProperties._color.makeName(), SRGBColor{ tint._r, tint._g, tint._b, alpha }.toLinear() );
        }
        else
        {
            const float32 roughness = unorm16::fromRaw( static_cast<uint16>( _churnRandom.nextUint() & 0xFFFFu ) ).toFloat();
            pInstance->setScalarParameter( kMaterialStandardProperties._roughness.makeName(), roughness );
        }
    }

    void StressTestScene::updateMaterialChurn( GameObjectManager* pObjects )
    {
        const uint32 valueChurn   = static_cast<uint32>( gv_stressTestMaterialChurn );
        const uint32 addChurn     = static_cast<uint32>( gv_stressTestMaterialChurnAdd );
        const uint32 keywordEvery = static_cast<uint32>( gv_stressTestMaterialChurnKeyword );
        const uint32 swapChurn    = static_cast<uint32>( gv_stressTestMaterialChurnSwap );
        if ( ( valueChurn | addChurn | keywordEvery | swapChurn ) == 0u )
            return;

        const uint32 cubeCount = static_cast<uint32>( _listBenchMesh.size() );
        if ( pObjects == nullptr || cubeCount == 0 )
            return;

        ++_churnFrame;

        // 1) 값만 흔듭니다. 배치 구성은 그대로이고 머티리얼 바이트만 바뀝니다.
        for ( uint32 step = 0; step < valueChurn && _listChurnInstance.empty() == false; ++step )
        {
            churnInstanceValue( _listChurnInstance[_churnRandom.nextUint() % _listChurnInstance.size()].get() );
        }

        // 2) 집합을 흔듭니다. 붙이면 배치가 갈리고 원소가 늘어나며, 제거하면 회수와 재사용이 실행됩니다.
        for ( uint32 step = 0; step < addChurn; ++step )
        {
            MeshComponent* pMesh = pObjects->resolveComponent( _listBenchMesh[_churnRandom.nextUint() % cubeCount] );
            if ( pMesh == nullptr )
                continue;

            // 목록이 상한에 닿으면 제거하는 쪽으로 기웁니다. 상한이 없으면 큐브 수만큼 늘어나 이 스위치가
            // 사실상 -gv_stressTestMaterialInstances 와 같아지고, "붙였다 뗐다" 를 측정하지 못합니다.
            const bool bDrop = ( _listChurnInstance.size() >= kChurnInstanceCap ) || ( ( _churnRandom.nextUint() & 3u ) == 0u );
            if ( bDrop )
            {
                const shared_ptr<MaterialInstance> dropped = pMesh->getMaterialInstance();
                if ( dropped == nullptr )
                    continue;
                // 큐브에서 분리하고 이 목록에서도 해제합니다. 목록에 남겨 두면 참조가 사라지지 않아
                // 회수 경로가 영영 실행되지 않습니다. 렌더 패킷이 아직 참조하고 있으면 거기서 마지막으로 해제됩니다.
                pMesh->setMaterialInstance( nullptr );
                releaseChurnInstance( dropped.get() );
                continue;
            }

            Material* pParent = pMesh->getMaterial();
            if ( pParent == nullptr )
                continue;
            // 부모는 그 큐브가 쓰는 머티리얼이어야 합니다. 불투명 큐브에 유리 머티리얼을 부모로 주면 블렌드
            // 모드가 뒤집혀 이미지가 달라지고, 스트레스 테스트가 아니라 버그가 됩니다.
            shared_ptr<MaterialInstance> instance = MaterialInstance::create( pParent );
            churnInstanceValue( instance.get() );
            _listChurnInstance.push_back( instance );
            pMesh->setMaterialInstance( std::move( instance ) );
        }

        // 3) 교체합니다. 이미 있는 다른 인스턴스(같은 부모)로 바꾼다 — 새 키가 아니라 큐브가 드는 배치만 바뀐다.
        for ( uint32 step = 0; step < swapChurn && _listChurnInstance.empty() == false; ++step )
        {
            MeshComponent* pMesh = pObjects->resolveComponent( _listBenchMesh[_churnRandom.nextUint() % cubeCount] );
            if ( pMesh == nullptr || pMesh->getMaterialInstance() == nullptr )
                continue;
            const shared_ptr<MaterialInstance>& target      = _listChurnInstance[_churnRandom.nextUint() % _listChurnInstance.size()];
            const bool                          bSameParent = target != nullptr && target != pMesh->getMaterialInstance() && target->getParent() == pMesh->getMaterial();
            if ( bSameParent )
                pMesh->setMaterialInstance( target );
        }

        // 4) 퍼뮤테이션을 흔듭니다. 셰이더가 다시 컴파일되므로 주기를 길게 줍니다.
        const bool bShouldChurnKeywords = keywordEvery > 0 && ( _churnFrame % keywordEvery ) == 0 && _listChurnInstance.empty() == false;
        if ( bShouldChurnKeywords )
        {
            MaterialInstance* pInstance = _listChurnInstance[_churnRandom.nextUint() % _listChurnInstance.size()].get();
            const Material*   pParent   = pInstance != nullptr ? pInstance->getParent() : nullptr;
            if ( pParent != nullptr )
            {
                // 부모가 선언한 런타임 스위치만 흔든다 — 인스턴스는 그것만 받는다(그 밖의 퍼뮤테이션은 쿠킹하지 않은 조합이라 배포에서 대체 해시로 그린다).
                vector<const MaterialStaticSwitch*> listRuntimeSwitch;
                for ( const MaterialStaticSwitch& entry : pParent->getPermutations()._listStaticSwitch )
                {
                    if ( entry._bShaderFeature == SW_FALSE )
                        listRuntimeSwitch.push_back( &entry );
                }
                if ( listRuntimeSwitch.empty() == false )
                {
                    const hashed_string switchName( listRuntimeSwitch[_churnRandom.nextUint() % listRuntimeSwitch.size()]->_name.c_str() );
                    const bool          bEnable   = ( _churnRandom.nextUint() & 1u ) != 0u;
                    const bool          bAccepted = pInstance->setKeywordEnabled( switchName, bEnable );
                    SW_ASSERT( bAccepted ); // 부모가 선언한 것만 골랐다
                }
            }
        }
    }

    void StressTestScene::spawnRigSlope( Scene* pScene, GameObjectManager& objects, float32 halfWidth )
    {
        // 기울어진 바닥입니다. 물리용 정적 상자(발 디딤의 광선이 맞는 대상)와, 같은 위치와 크기의 큐브(화면에 보이는 것)로 이루어집니다.
        const float3  slopeRotation{ 0.0f, 0.0f, _settings._rigSlopeAngle.radians() };
        const float3& slopeCenter = _settings._rigSlopeCenter;
        GameObject*   pSlope      = createBenchObject( objects, "RigSlope" );
        if ( pSlope == nullptr )
            return;
        RigidBodyComponent* pBody = pSlope->addComponent<RigidBodyComponent>();
        if ( pBody != nullptr )
        {
            PhysicsShapeDesc3D box{};
            box._halfExtents = float3{ halfWidth, _settings._rigSlopeHalfThickness, _settings._rigSlopeHalfDepth };
            pBody->setShape( box );
            pBody->setBodyType( PhysicsBodyType::Static );
            pBody->setLocalPosition( slopeCenter );
            pBody->setLocalRotation( slopeRotation );
            _listBenchExtra.push_back( pBody->getHandle() );
        }
        MeshComponent* pVisual = pSlope->addComponent<MeshComponent>();
        if ( pVisual != nullptr )
        {
            pVisual->setMesh( PrimitiveMeshBuilder::createPrimitive( MeshAssetFormat::kBuiltinCube ) );
            pVisual->setMaterial( pScene->getMaterial() );
            pVisual->setLocalPosition( slopeCenter );
            pVisual->setLocalRotation( slopeRotation );
            pVisual->setLocalScale( float3{ halfWidth * 2.0f, _settings._rigSlopeHalfThickness * 2.0f, _settings._rigSlopeHalfDepth * 2.0f } );
            pVisual->setVisible( true );
        }
    }

    void StressTestScene::spawnRigLookTarget( Scene* pScene, GameObjectManager& objects )
    {
        // 시선 목표인 작은 구입니다. update 가 기사 앞에서 원을 그리며 움직입니다.
        GameObject* pLook = createBenchObject( objects, "RigLookTarget" );
        if ( pLook == nullptr )
            return;
        MeshComponent* pBall = pLook->addComponent<MeshComponent>();
        if ( pBall == nullptr )
            return;
        pBall->setMesh( PrimitiveMeshBuilder::createPrimitive( MeshAssetFormat::kBuiltinSphere ) );
        pBall->setMaterial( pScene->getMaterial() );
        pBall->setLocalScale( float3{ _settings._rigLookTargetScale } );
        pBall->setLocalPosition( _settings._rigLookTargetStart );
        pBall->setVisible( true );
        _rigLookTarget = TComponentHandle<MeshComponent>{ pBall };
        _listBenchExtra.push_back( pBall->getHandle() );
    }

    shared_ptr<const Skeleton> StressTestScene::createSingleBoneSkeleton()
    {
        shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
        (void)skeleton->addBone( hashed_string( "root" ), constant::InvalidIndex::kInt32, BoneTransform{} );
        return skeleton;
    }

    SkeletalMeshComponent* StressTestScene::spawnRigWeapon( GameObjectManager& objects, GameObject* pKnight, SkeletalMeshComponent* pBody, bool bRig )
    {
        // 무기 유닛입니다. 리그(CopyTransform)가 오른손 소켓 위치를 따라갑니다. 스킨이 없는 쇠뇌를 루트 본에 묶은 사본으로 그립니다.
        GameObject*            pWeapon     = createBenchObject( objects, "RigWeapon" );
        SkeletalMeshComponent* pWeaponUnit = ( pWeapon != nullptr ) ? StressTestSceneInternal::addUnit( *pWeapon, _settings._rigWeaponMesh.path(), _settings._rigWeaponMaterial.path() ) : nullptr;
        // 사본을 만들 원본은 지금 있어야 한다 — 컴포넌트의 비동기 로드를 기다리지 않고 같은 로드를 동기로 받는다(`MeshCache::load`).
        const shared_ptr<Mesh> weaponSource = MeshCache::load( _settings._rigWeaponMesh, MeshCPUAccess::Keep );
        if ( pWeaponUnit == nullptr || weaponSource == nullptr )
            return pWeaponUnit;
        (void)pWeapon->attachToParent( pKnight ); // 방금 만든 오브젝트끼리라 순환이 없어 실패하지 않는다
        // 리그는 데이터 스켈레톤을 받은 유닛에만 묶인다(암묵 스켈레톤이면 묶지 않아 쇠뇌가 손을 따르지 못하고 바닥에 남는다) — 루트 본 하나를 데이터로 준다.
        pWeaponUnit->setSkeleton( createSingleBoneSkeleton() );
        // 본 하나(0)에 가중치 1 — 암묵 스켈레톤 유닛(무기)이 루트 본 포즈로 움직인다.
        pWeaponUnit->setMesh( Mesh::getOrCreateRigidSkinSource( *weaponSource ) );
        pWeaponUnit->resolveRenderAssets();
        PoseModifierComponent* pWeaponRig = pWeapon->addComponent<PoseModifierComponent>();
        if ( pWeaponRig != nullptr )
        {
            pWeaponRig->setRigPath( _settings._rigWeaponRig );
            pWeaponRig->linkUnit( "Body", pBody );
            pWeaponRig->setRigEnabled( bRig );
        }
        _listBenchExtra.push_back( pWeaponUnit->getHandle() );
        return pWeaponUnit;
    }

    void StressTestScene::spawnRigCape( GameObjectManager& objects, GameObject* pKnight, SkeletalMeshComponent* pBody, bool bRig )
    {
        // 망토 유닛입니다. 데모 데이터에는 사슬 뼈가 네 개 있습니다. 루트 뼈는 가슴 위치를 따라가고(CopyTransform) 나머지는 스프링으로 움직입니다.
        GameObject*            pCape      = createBenchObject( objects, "RigCape" );
        SkeletalMeshComponent* pCapeUnit  = ( pCape != nullptr ) ? StressTestSceneInternal::addUnit( *pCape, _settings._rigCapeMesh.path(), _settings._rigCapeMaterial.path() ) : nullptr;
        const shared_ptr<Mesh> capeSource = MeshCache::load( _settings._rigCapeMesh, MeshCPUAccess::Keep ); // 무기와 같다 — 사본의 원본은 동기로 받는다
        if ( pCapeUnit == nullptr || capeSource == nullptr )
            return;
        (void)pCape->attachToParent( pKnight ); // 방금 만든 오브젝트끼리라 순환이 없어 실패하지 않는다
        pCapeUnit->setSkeletonPath( _settings._rigCapeSkeleton );
        pCapeUnit->setMesh( StressTestSceneInternal::createCapeSkinnedCopy( *capeSource, pCapeUnit->getSkeleton() ) );
        pCapeUnit->resolveRenderAssets();
        PoseModifierComponent* pCapeRig = pCape->addComponent<PoseModifierComponent>();
        if ( pCapeRig != nullptr )
        {
            pCapeRig->setRigPath( _settings._rigCapeRig );
            pCapeRig->linkUnit( "Body", pBody );
            pCapeRig->setRigEnabled( bRig );
        }
        _listBenchExtra.push_back( pCapeUnit->getHandle() );
    }

    void StressTestScene::spawnRigKnight( GameObjectManager& objects, uint32 index, float32 origin, bool bRig, const shared_ptr<SocketSet>& weaponSockets )
    {
        StringBuilder<constant::buffer::kMax64> name;
        name.append( "RigKnight_" ).append( index );
        GameObject* pKnight = createBenchObject( objects, hashed_string( name.c_str(), name.size() ) );
        if ( pKnight == nullptr )
            return;
        SkeletalMeshComponent*     pBody     = StressTestSceneInternal::addUnit( *pKnight, _settings._knightMesh.path(), _settings._knightMaterial.path() );
        SkeletalAnimatorComponent* pAnimator = pKnight->addComponent<SkeletalAnimatorComponent>();
        if ( pBody == nullptr || pAnimator == nullptr )
            return;
        pBody->setSkeletonPath( _settings._knightSkeleton );
        // 기사는 +Z 방향을 봅니다. 카메라(-Z 쪽)를 보도록 돌립니다. 기사는 X 축을 따라 한 줄로 서고, 바닥이 기울어 있어서 사람마다 땅 높이가 다릅니다.
        const float32 x = origin + static_cast<float32>( index ) * _settings._rigSpacing;
        pBody->setLocalPosition( float3{ x, MathUtil::tan( _settings._rigSlopeAngle.radians() ) * x, 0.0f } );
        pBody->setLocalRotation( float3{ 0.0f, MathUtil::kPi, 0.0f } );
        pAnimator->setAnimationSetPath( _settings._knightClips.c_str() );
        pAnimator->setInitialState( _settings._rigAimState.c_str() );
        _listRigBody.push_back( TComponentHandle<SkeletalMeshComponent>{ pBody } );
        _listBenchExtra.push_back( pBody->getHandle() );

        SkeletalMeshComponent* pWeaponUnit = spawnRigWeapon( objects, pKnight, pBody, bRig );
        spawnRigCape( objects, pKnight, pBody, bRig );

        PoseModifierComponent* pBodyRig = pKnight->addComponent<PoseModifierComponent>();
        if ( pBodyRig != nullptr )
        {
            pBodyRig->setRigPath( _settings._rigKnightRig );
            pBodyRig->linkUnit( "Weapon", pWeaponUnit, weaponSockets );
            pBodyRig->setRigEnabled( bRig );
        }
    }

    void StressTestScene::spawnRigCharacters( uint32 characterCount )
    {
        Scene* const pScene = ensureBenchScene();
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
            return;
        GameObjectManager& objects = *pScene->getObjectManager();
        const bool         bRig    = gv_stressTestRigEnabled != 0;

        const float32 halfWidth =
            MathUtil::max( _settings._rigSlopeMinHalfWidth, 0.5f * static_cast<float32>( characterCount ) * _settings._rigSpacing + _settings._rigSlopeEndMargin );
        spawnRigSlope( pScene, objects, halfWidth );
        spawnRigLookTarget( pScene, objects );

        SocketTypeTable       types;
        shared_ptr<SocketSet> weaponSockets = make_shared<SocketSet>();
        if ( types.loadDefault() == false )
            SW_LOG_ERROR_ID( "StressTestScene.FailedReadDefaultSocket", "[Bench] Failed to read the default socket type table the crossbow sockets need." );
        else if ( weaponSockets->loadFromAsset( _settings._rigWeaponSockets.getAssetID(), types ) == false )
            SW_LOG_ERROR_ID( "StressTestScene.FailedReadCrossbowSockets", "[Bench] Failed to read the crossbow sockets '%#'.", _settings._rigWeaponSockets.c_str() );

        const float32 origin = -0.5f * static_cast<float32>( characterCount - 1 ) * _settings._rigSpacing;
        for ( uint32 index = 0; index < characterCount; ++index )
        {
            spawnRigKnight( objects, index, origin, bRig, weaponSockets );
        }

        const float32 halfExtent = MathUtil::max( _settings._rigMinHalfExtent, halfWidth );
        spawnLight( pScene, halfExtent );
        applyFraming( pScene, FramingRows::get()._rig );
        SW_LOG_INFO_ID( "StressTestScene.PlacedRigKnightsSlope", "[Bench] Placed %# rig knights on the slope (rig %#).", characterCount, bRig ? "on" : "off" );
    }

    void StressTestScene::frameRigCameras( Scene* pScene )
    {
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
            return;
        const uint32  count    = static_cast<uint32>( _listRigBody.size() );
        const float32 halfSpan = 0.5f * static_cast<float32>( count ) * _settings._rigSpacing;
        for ( CameraComponent* pCamera : StressTestSceneInternal::collectFramedCameras( *pScene->getObjectManager() ) )
        {
            if ( count <= 1 )
            {
                // 한 명 — 상반신 · 다리가 함께 들어오게 비스듬히 가까이(손잡이 · 시선 · 망토 · 발이 한 화면).
                const float3 arrEye[] = { _settings._rigViewFrontLeft, _settings._rigViewFront, _settings._rigViewRightSide, _settings._rigViewBackRight };
                pCamera->setLocalPosition( arrEye[static_cast<int32>( gv_stressTestRigView )] );
                pCamera->lookAt( _settings._rigViewFocus );
                continue;
            }
            const float32 distance = StressTestSceneInternal::computeFitDistance( pCamera->getFieldOfViewY(), halfSpan * _settings._characterFrameMargin, halfSpan * StressTestSceneInternal::kFitFallbackScale );
            pCamera->setLocalPosition( float3{ 0.0f, _settings._characterEyeHeight, -distance } );
            pCamera->lookAt( float3{ 0.0f, _settings._characterLookHeight, 0.0f } );
        }
    }

    void StressTestScene::updateRigCharacters( GameObjectManager* pObjects )
    {
        if ( _listRigBody.empty() || pObjects == nullptr )
            return;

        // `-gv_stressTestAnimate=0` 이면 화면을 멈춰 둡니다(스크린샷 비교용). 시선 목표와 몸 돌리기를 움직이지 않습니다.
        const float32 time = ( gv_stressTestAnimate != 0 ) ? _benchElapsed : _settings._rigStill.toSecondsFloat32();
        if ( MeshComponent* pBall = pObjects->resolveComponent( _rigLookTarget ) )
        {
            pBall->setLocalPosition( float3{ _settings._rigLookSwing * MathUtil::sin( time * _settings._rigLookSwingRate ),
                                             _settings._rigLookHeight + _settings._rigLookBob * MathUtil::sin( time * _settings._rigLookBobRate ), _settings._rigLookDepth } );
        }
        // 몸을 좌우로 틀어 망토가 관성으로 흔들리게 한다(스프링 본은 월드 공간 입자라 몸이 돌면 뒤처진다).
        const float32 yaw = MathUtil::kPi + ( ( gv_stressTestAnimate != 0 ) ? _settings._rigSwayAngle.radians() * MathUtil::sin( time * _settings._rigSwayRate ) : 0.0f );
        for ( const TComponentHandle<SkeletalMeshComponent> handle : _listRigBody )
        {
            if ( SkeletalMeshComponent* pBody = pObjects->resolveComponent( handle ) )
                pBody->setLocalRotation( float3{ 0.0f, yaw, 0.0f } );
        }
    }

    /**
     * @brief `-gv_stressTestUiNameplates=K`: 앞쪽 벤치 큐브 K 개에 RTS 이름(이름 한 줄과 HP 막대)를 붙입니다.
     * @details 월드 공간 UI 를 대량으로 그리는 비용을 측정합니다. 마커 투영과 그리기 목록 만들기는 게임 스레드에서, 캔버스 업로드와 그리기는 렌더 스레드에서 합니다.
     *          기준은 RTS 유닛 2,000개입니다. 게임 스레드 `GT.UI.*` 의 합이 0.5ms 를 넘으면 투영, 컬링, 간접 드로우를 컴퓨트로 옮길지 결정합니다.
     *          HP 는 큐브마다 다른 고정값입니다. 바뀌지 않는 트리 출력을 재사용하는 방식이 어디까지 적용되는지도 함께 봅니다.
     *          `-gv_stressTestUiMarkers` 와 함께 주면 이름이 우선합니다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestUiNameplates, 0, "앞쪽 벤치 큐브 K 개에 RTS 이름표(이름 글 + HP 막대)를 붙인다 (0=사용 안 함)" );

    /**
     * @brief `-gv_stressTestUiHangulGlyphs=N`: `gv_stressTestWatchFrame` 프레임에 서로 다른 한글 음절 N 개로 된 긴 글을 화면에 띄웁니다.
     * @details 새 글리프 수백 개를 처음 그리는 프레임(래스터화, SDF, 아틀라스 업로드)의 최악 시간을 측정합니다. 프로파일 목록의 `GT.Frame` max 와 `RT.Canvas.Upload` max 를 봅니다.
     *          히치가 4ms 를 넘으면 SDF 를 컴퓨트(점프 플러딩)로 만들지 결정합니다.
     *          `-lang=ko` 로 실행해야 합니다. 영어 문화권의 대체 글꼴 체인에는 한글 글꼴이 없어서 글자가 두부(□)로만 그려지고, 그러면 측정이 되지 않습니다. 시스템에도 한글 글꼴이 있어야 합니다.
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestUiHangulGlyphs, 0, "감시 값 프레임에 서로 다른 한글 음절 N 개의 긴 글을 띄운다(새 글리프 첫 프레임 측정, 0=사용 안 함)" );

    /**
     * @brief `-gv_stressTestSceneLoadPath=<guid:… 나 에셋 경로>`: `gv_stressTestWatchFrame` 프레임에 이 씬을 비동기로 엽니다.
     * @details 워커가 파싱하고 오브젝트를 생성하는 동안과, 활성 씬을 바꾸는 프레임의 최악 시간을 측정합니다(`GT.Frame` 의 p99와 max). 로드 자체에 걸린 시간은
     *          로그의 `'Scene.load.parse'` 와 `'Scene.load.instantiate'` 에 나옵니다. 쿠킹한 결과를 측정하려면 `--cooked-dir` 로 쿠킹 폴더를 마운트합니다.
     */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalAssetPath, gv_stressTestSceneLoadPath, "", "감시 값 프레임에 이 씬을 비동기로 연다(guid: 참조나 에셋 경로 — 로드 중 최악 프레임 측정, 비우면 사용 안 함)" );

    /**
     * @brief `-gv_stressTestWatchFrame=F`: 한 번 일어나는 감시 값(한글 글, 씬 로드)을 거는 벤치 프레임입니다.
     * @details 프로파일 측정 창은 워밍업(60 프레임) 뒤에 시작하므로 그보다 뒤여야 표에 잡힌다.
     */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestWatchFrame, 180, "한 번 일어나는 벤치 감시 값(한글 글 · 씬 로드)을 거는 프레임(측정 창 워밍업 60 뒤)", 1, MathUtil::kMaxInt32 );

    bool StressTestScene::attachNameplate( GameObject& object, uint32 index ) const
    {
        if ( gv_stressTestUiNameplates <= 0 || index >= static_cast<uint32>( gv_stressTestUiNameplates ) )
            return false;
        WidgetComponent* pPlate = object.addComponent<WidgetComponent>();
        if ( pPlate == nullptr )
            return false;
        unique_ptr<BoxPanel> column = make_unique<BoxPanel>();
        column->setOrientation( UIOrientation::Vertical );
        column->setSpacing( _settings._nameplateSpacing );
        unique_ptr<TextWidget> name = make_unique<TextWidget>();
        name->setLocalized( false );
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "Unit %#", index );
        name->setText( textBuilder.toString() );
        StressTestSceneInternal::setFixedSize( *name, _settings._nameplateWidth, _settings._nameplateTextHeight );
        (void)column->addChild( std::move( name ) );
        unique_ptr<ProgressBarWidget> health = make_unique<ProgressBarWidget>();
        health->setPercent( StressTestSceneInternal::kHealthFloor + StressTestSceneInternal::kHealthSpan * static_cast<float32>( ( index * 7u ) % StressTestSceneInternal::kHealthStepCount ) / static_cast<float32>( StressTestSceneInternal::kHealthStepCount ) );
        health->setFillColor( _settings._nameplateFillColor.toEncoded() ); // UI 는 감마 공간이다
        health->setBackgroundColor( _settings._nameplateBackgroundColor.toEncoded() );
        StressTestSceneInternal::setFixedSize( *health, _settings._nameplateWidth, _settings._nameplateBarHeight );
        (void)column->addChild( std::move( health ) );
        pPlate->setSpace( WidgetSpace::Screen );
        pPlate->setWorldOffset( float3{ 0.0f, _settings._nameplateHeight, 0.0f } );
        pPlate->setContent( std::move( column ) );
        return true;
    }

    void StressTestScene::updateProbes( GameObjectManager* pObjects )
    {
        ++_probeFrame;
        if ( _probeFrame != static_cast<uint32>( static_cast<int32>( gv_stressTestWatchFrame ) ) )
            return;

        if ( gv_stressTestUiHangulGlyphs > 0 && pObjects != nullptr )
        {
            // 화면 마커는 주 씬 컴포넌트의 월드 점을 투영한다. 없으면 마커가 접혀 글리프를 하나도 만들지 않는다(격자 가운데인 원점에 둔다).
            static const hashed_string s_hangulTextName( "StressTestHangulText" ); // 프레임 함수 안이라 이름은 한 번만 만든다
            GameObject*                pObject = createBenchObject( *pObjects, s_hangulTextName );
            SceneComponent*            pAnchor = ( pObject != nullptr ) ? pObject->addComponent<SceneComponent>() : nullptr;
            WidgetComponent*           pText   = ( pAnchor != nullptr ) ? pObject->addComponent<WidgetComponent>() : nullptr;
            if ( pText != nullptr )
            {
                unique_ptr<TextWidget> text = make_unique<TextWidget>();
                text->setLocalized( false );
                text->setText( StressTestSceneInternal::makeHangulText( static_cast<uint32>( gv_stressTestUiHangulGlyphs ) ) );
                StressTestSceneInternal::setFixedSize( *text, _settings._hangulTextWidth, 0.0f ); // 높이는 줄 바꿈한 글이 정한다
                pText->setSpace( WidgetSpace::Screen );
                pText->setContent( std::move( text ) );
                _listBenchExtra.push_back( pText->getHandle() );
                SW_LOG_INFO_ID( "StressTestScene.ProbeFrameHangulSyllables", "[Bench] probe frame %#: %# Hangul syllables on screen", _probeFrame, static_cast<int32>( gv_stressTestUiHangulGlyphs ) );
            }
        }

        const string sceneLoadPath = gv_stressTestSceneLoadPath.getPath();
        if ( sceneLoadPath.empty() == false )
        {
            SceneSubsystem* pSceneManager = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
            const bool      bRequested    = pSceneManager != nullptr && pSceneManager->loadSceneAsync( sceneLoadPath, SceneLoadType::Travel ).isValid();
            SW_LOG_INFO_ID( "StressTestScene.ProbeFrameAsyncScene", "[Bench] probe frame %#: async scene load '%#' %#", _probeFrame, sceneLoadPath.c_str(), bRequested ? "requested" : "failed" );
        }
    }

    bool StressTestSceneSettings::loadForGame( StressTestSceneSettings& outSettings )
    {
        outSettings = StressTestSceneSettings{};
        string               path;
        const expected<void> found = GamePackDataUtil::tryMakeTypePath( GameInstanceSubsystem::getSubsystem<const GameConfig>()._packRoot.get(), kDataType, path );
        if ( found.has_value() == false )
        {
            SW_LOG_ERROR_ID( "StressTestScene.NoSettingsPath", "[Bench] the game has no bench settings path: %#", found.error() );
            return false;
        }
        const bool bRead = ReflectedXMLFile::loadDesc( AssetID{ path }, outSettings );
        if ( bRead == false )
            SW_LOG_ERROR_ID( "StressTestScene.FailedReadNotSetting", "[Bench] Failed to read %#.", path );
        return bRead;
    }

    /** @brief 벤치 장면 설정(`StressTestSceneSettings`)의 데이터 파일 종류입니다(스키마 테스트가 이 줄로 파일을 읽어 본다). */
    SW_ASSET_TYPE( StressTestSceneSettings, AssetTypeDesc::makePackData( StressTestSceneSettings::kDataType, AssetTypeLoader::with<StressTestSceneSettings, &loadBenchSceneSettings>( MemoryTag::Game ) ) );
} // namespace sw
