/**
 * @file TextureStreamingSubsystem.cpp
 * @brief 텍스처 밉 요청 우선순위입니다 — 화면에서 큰 메시가 쓰는 텍스처의 위쪽 밉을 먼저 올리게 `TextureCache` 에 화면 크기를 알립니다. 씬 서브시스템(`ISceneSubsystem`)라 매니저마다 하나 있고,
 *        `SceneFrameStep::FlushEnd` 단계(그리기 전)에서 돕니다.
 * @details 텍스처 밉 스트리밍(`TextureCache::updateStreaming`)은 아래쪽 밉으로 먼저 보이고 위쪽 밉을 프레임에 둘씩 바꿔 끼운다. 순서가 읽힌 차례뿐이면 멀리 있는 작은 물체의 텍스처가 가까운 큰 물체보다
 *          먼저 선명해질 수 있다(언리얼 텍스처 스트리머는 보이는 것의 wanted mip 부터 올린다). 여기서는 메시 컴포넌트마다 `MeshLODSubsystem` 이 쓰는 같은 화면 크기(경계 구의 화면 높이 비율, 주 시점 ·
 *          추가 뷰 · 대기 뷰 중 가장 큰 것)를 구해 그 머티리얼의 텍스처마다 가장 큰 값을 `TextureCache::recordStreamingDemand` 로 알린다. 대기 뷰(컷 프리롤)가 있으면 곧 볼 것도 같이 앞선다.
 *          화면 크기 앞에 메시 자리의 스트리밍 우선순위(`SceneStreamingSubsystem::computePriorityAt` — 셀 로드 차례와 같은 값)를 둔다: 급한 스트리밍 소스가 덮는 자리의 텍스처를
 *          먼저 올리고, 소스 반경 밖(HLOD 대리가 그리는 먼 영역)은 `Lowest` 로 뒤에 선다. 스트리밍하지 않는 씬은 모두 `Normal` 이라 화면 크기 차례 그대로다.
 *          싸게 만든다: 모든 프리미티브를 `TextureStreamingDemand::kRoundFrames` 프레임에 나눠 한 바퀴를 돈다(`computeSliceCount`, 언리얼 텍스처 스트리머의 단계 분할). 텍스처 요구는 마지막으로
 *          끝난 바퀴의 값을 프레임마다 다시 알린다 — 내리기(R6-6)가 알림이 없는 프레임을 안 보인 것으로 세기 때문이다. 시간이 아니라 개수로 나눠 결정적 실행에서도 같다.
 *          UV 밀도(텍셀 대 화면 픽셀)는 모르므로 화면 크기만 쓴다 — 같은 머티리얼의 텍스처는 같은 우선도를 받는다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/MeshLODSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Scene/SceneStreamingSubsystem.h"

namespace sw
{
    /** @class TextureStreamingSubsystem @brief 씬 하나의 텍스처 밉 요청 우선순위 알림입니다. 파일 머리말 참고. */
    class TextureStreamingSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 텍스처 스트리밍은 그리기 전용이다.
        /** @brief 씬 서브시스템 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        /** @brief 서브시스템 이름입니다. */
        SW_SUBSYSTEM_NAME( "TextureStreamingSubsystem" );

        explicit TextureStreamingSubsystem( GameObjectManager& manager );
        ~TextureStreamingSubsystem() override                                    = default;
        TextureStreamingSubsystem( const TextureStreamingSubsystem& )            = delete;
        TextureStreamingSubsystem& operator=( const TextureStreamingSubsystem& ) = delete;

        /** @brief 프레임 단계 `FlushEnd` 에서 프리미티브 한 몫의 화면 크기를 재고, 끝난 바퀴의 요구를 `TextureCache` 에 알립니다. */
        void update( GameSeconds deltaTime ) override;
        /** @brief 씬을 비우면 진행 중인 바퀴와 지난 요구를 버립니다. */
        void onSceneCleared() override
        {
            _mapRoundDemand.clear();
            _mapPublishedDemand.clear();
            _cursor      = 0;
            _bFirstRound = SW_TRUE;
        }

    private:
        GameObjectManager&                                     _manager;
        unordered_map<const Material*, TextureStreamingDemand> _mapMaterialDemand;   ///< 이번 프레임 몫의 머티리얼별 합친 요구(재사용). 같은 머티리얼을 쓰는 메시가 경로 글을 되풀이하지 않는다
        unordered_map<string, TextureStreamingDemand>          _mapRoundDemand;      ///< 진행 중인 바퀴의 텍스처 캐시 열쇠별 요구. 머티리얼 포인터는 프레임을 넘겨 쥐지 않는다
        unordered_map<string, TextureStreamingDemand>          _mapPublishedDemand;  ///< 마지막으로 끝난 바퀴의 요구 — 프레임마다 다시 알린다
        vector<TextureStreamingDemand>                         _listMeshDemand;      ///< 이번 프레임 몫의 프리미티브 순서 요구(재사용). 워커는 자기 칸에만 쓴다
        vector<string_view>                                    _listCacheKeyScratch; ///< 텍스처 캐시 열쇠 뷰(재사용)
        uint32                                                 _cursor;              ///< 다음에 잴 프리미티브 칸(`PrimitiveRegistry::getAll` 은 칸을 옮기지 않는다)
        uint8                                                  _bFirstRound;         ///< 씬을 비운 뒤 프리미티브가 있는 바퀴를 아직 끝내지 않았다
    };

    SW_SCENE_SUBSYSTEM( TextureStreamingSubsystem, FlushEnd, SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure, SceneDataKind::Transform } ) )

    TextureStreamingSubsystem::TextureStreamingSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _mapMaterialDemand{}
        , _mapRoundDemand{}
        , _mapPublishedDemand{}
        , _listMeshDemand{}
        , _listCacheKeyScratch{}
        , _cursor{ 0 }
        , _bFirstRound{ SW_TRUE }
    {
    }

    void TextureStreamingSubsystem::update( GameSeconds /*deltaTime*/ )
    {
        AssetManager* pAssets = _manager.getSceneEngineSubsystems()._pAssetManager;
        if ( pAssets == nullptr )
            return;
        // 기다리는 올리기가 없어도 알린다 — 내리기(R6-6)가 오래 안 보인 텍스처와 화면에서 작은 텍스처를 이 알림으로 가린다.
        TextureCache&                  textures  = pAssets->getAssetCache<TextureCache>();
        const MeshLODSubsystem&        lodSystem = _manager.getSubsystem<MeshLODSubsystem>();
        const SceneStreamingSubsystem& streaming = _manager.getSubsystem<SceneStreamingSubsystem>(); // 원점은 이 단계 동안 바뀌지 않는다(갱신은 `DestroyPost`)
        if ( lodSystem.hasViews() == false )
            return; // 뷰가 없으면(넣기 전 · 카메라 없는 프레임) 화면 크기를 모른다 — 0 으로 적으면 밉을 내린다
        SW_PROFILE_SCOPE( "GT.TextureStreaming.recordScreenSize" );
        // 화면 크기 재기는 메시마다 독립이라 워커로 나눈다 — 본문은 뷰(`MeshLODSubsystem`, 이 단계 동안 바뀌지 않는다)와 메시의 월드 캐시를 읽고 자기 칸에만 쓴다.
        // 머티리얼별 최댓값 모으기는 이 스레드가 목록 순서로 한다(맵은 공유 쓰기다). 최댓값 규칙이라 결과는 나누는 방법과 무관하다.
        // 메시 LOD(`MeshLODSubsystem::update`)의 결과는 읽지 않는다 — 둘 다 뷰만 입력이라 사이에 기다릴 의존이 없다(같은 단계에서 차례로 돈다).
        // 월드 캐시는 읽기만 해야 한다 — 남은 더티가 있으면 먼저 펼친다(`MeshLODSubsystem::update` 와 같은 규칙).
        if ( _manager.hasDirtySceneTransforms() )
            _manager.flushSceneTransforms();
        const vector<MeshComponent*>& listPrimitive = _manager.getPrimitiveRegistry().getAll();
        const uint32                  count         = static_cast<uint32>( listPrimitive.size() );
        // 바퀴가 도는 사이 목록이 줄어 커서가 넘었으면 처음부터 다시 돈다.
        const uint32 begin = _cursor < count ? _cursor : 0;
        if ( begin == 0 )
            TextureStreamingDemand::resetTable( _mapRoundDemand );
        const uint32 sliceCount = MathUtil::min( count - begin, TextureStreamingDemand::computeSliceCount( count, _bFirstRound == SW_TRUE ) );
        _listMeshDemand.resize( sliceCount );
        engine::parallelFor( span<TextureStreamingDemand>( _listMeshDemand ), ParallelSchedule::byCost(), [&lodSystem, &streaming, &listPrimitive, begin]( uint32 sliceIndex, TextureStreamingDemand& outDemand )
        {
            const uint32 index = begin + sliceIndex;
            // 화면 크기 × UV 밀도 / 반지름 — 화면에서 UV 한 단위가 덮는 픽셀의 대리값이다(배율은 밀도 · 반지름에 같이 들어 지워진다). 같은 화면 크기라도
            // UV 를 촘촘히 펼친 메시가 위쪽 밉을 먼저 받는다(언리얼 텍스처 스트리밍의 UV density). UV 가 없는 메시는 0 이라 알리지 않는다.
            // 빈 칸(지운 프리미티브 — 레지스트리는 칸을 옮기지 않고 비워 둔다)은 0 이라 알리지 않는다.
            if ( listPrimitive[index] == nullptr )
            {
                outDemand = TextureStreamingDemand{};
                return;
            }
            const MeshComponent& mesh    = *listPrimitive[index];
            const Mesh* const    pMesh   = mesh.getMesh().get();
            const float32        density = pMesh != nullptr ? pMesh->getUVDensity() / MathUtil::max( pMesh->getBoundingRadius(), MathUtil::kEpsilon ) : 0.0f;
            outDemand._screenSize        = lodSystem.computeScreenSize( mesh ) * density;
            outDemand._priority          = streaming.computePriorityAt( mesh.getWorldPosition() ); // 셀 로드 차례와 같은 값(그 자리 셀을 덮는 원점 중 가장 급한 것)
        } );
        // 메시 패스는 머티리얼별 최댓값만 구한다. 글 만들기 · 경로 정규화 · 잠금은 머티리얼마다 한 번이다.
        _mapMaterialDemand.clear();
        for ( uint32 sliceIndex = 0; sliceIndex < sliceCount; ++sliceIndex )
        {
            if ( _listMeshDemand[sliceIndex]._screenSize <= 0.0f ) // 빈 칸도 여기서 빠진다
                continue;
            const Material* pMaterial = listPrimitive[begin + sliceIndex]->getMaterial();
            if ( pMaterial == nullptr )
                continue;
            const auto [it, bInserted] = _mapMaterialDemand.emplace( pMaterial, _listMeshDemand[sliceIndex] );
            if ( bInserted == false )
                it->second.merge( _listMeshDemand[sliceIndex] );
        }
        for ( const auto& [pMaterial, demand] : _mapMaterialDemand )
        {
            _listCacheKeyScratch.clear();
            pMaterial->collectTextureCacheKeys( _listCacheKeyScratch );
            for ( const string_view cacheKey : _listCacheKeyScratch )
            {
                TextureStreamingDemand::mergeInto( _mapRoundDemand, cacheKey, demand );
            }
        }
        _cursor = begin + sliceCount;
        if ( _cursor >= count )
        {
            std::swap( _mapPublishedDemand, _mapRoundDemand ); // sw::unordered_map 은 멤버 swap 이 없다
            _cursor = 0;
            if ( count > 0 )
                _bFirstRound = SW_FALSE;
        }
        textures.recordStreamingDemand( _mapPublishedDemand );
    }
} // namespace sw
