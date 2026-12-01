#include "pch.h"

#include "Editor/Viewport/Model/Gizmo/TerrainBrushViewModel.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Ray.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"

#include "Engine/Automation/Watch/AutomationWatchRegistry.h"
#include "Engine/Config/GameTimeScaleSubsystem.h"
#include "Engine/Console/DevCommandRegistrySubsystem.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Environment/Foliage/FoliageComponent.h"
#include "Engine/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/Environment/Terrain/LayerWeightsAsset.h"
#include "Engine/Environment/Terrain/TerrainComponent.h"
#include "Engine/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/Foundation/GameObjectHandle.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

#include "EngineDev/Environment/Terrain/TerrainHeightLayerStack.h"

#include <cmath>

namespace sw::editor
{
    namespace
    {
        struct TerrainBrushToolInternal
        {
            static constexpr float32 kMarchStep     = 0.5f; ///< 레이 전진 간격(m)
            static constexpr float32 kMarchDistance = 2000.0f;
            static constexpr uint32  kRefineSteps   = 10;
            static constexpr float32 kLift          = 0.05f; ///< 선이 지형에 묻히지 않게 띄우는 높이
            static constexpr uint32  kLayerCount    = TerrainComponent::kMaxLayerCount;
            static constexpr uint32  kMaxResolution = 4097; ///< 해상도 고르기의 상한(4096 셀 + 1). 높이 배열이 1,600 만 샘플(64 MB)이다

            /**
             * @brief 드래그 하나의 되돌리기 자료입니다. 닿은 사각형 안의 편집 전 · 후 값만 담습니다(행 우선, 사각형 너비).
             * @details 되돌리기 · 다시 하기 대리자 둘이 같은 자료를 나눠 쥔다.
             */
            struct EditRecord
            {
                GameObjectHandle            _object{};
                TerrainSampleRect           _rect{};
                vector<float32>             _listHeightBefore;
                vector<float32>             _listHeightAfter;
                vector<SurfaceLayerWeights> _listWeightBefore;
                vector<SurfaceLayerWeights> _listWeightAfter;
                vector<uint8>               _listHoleBefore;
                vector<uint8>               _listHoleAfter;
                TerrainBrushTarget          _target{ TerrainBrushTarget::Height };
            };

            /**
             * @brief 크기 바꾸기 하나의 되돌리기 자료입니다. 사각형으로 담을 수 없어(배열 크기가 바뀐다) 전후 해상도의 높이 · 구멍 전체를 담는다.
             * @details 되돌리기와 다시 하기 모두 `TerrainComponent::replaceHeightfield` 한 길로 쓴다.
             */
            struct ResizeRecord
            {
                GameObjectHandle _object{};
                uint32           _resolutionBefore{ 0 };
                uint32           _resolutionAfter{ 0 };
                vector<float32>  _listHeightBefore;
                vector<float32>  _listHeightAfter;
                vector<uint8>    _listHoleBefore;
                vector<uint8>    _listHoleAfter;
            };

            /** @brief 진행 중인 드래그입니다. 사본은 지형 전체이고 `_rect` 는 드래그가 지금까지 닿은 사각형입니다(구멍은 셀 좌표). */
            struct Stroke
            {
                GameObjectHandle            _object{};
                TerrainSampleRect           _rect{};
                vector<float32>             _listHeightBefore;
                vector<float32>             _listHeight;
                vector<SurfaceLayerWeights> _listWeightBefore;
                vector<SurfaceLayerWeights> _listWeight;
                vector<uint8>               _listHoleBefore;
                vector<uint8>               _listHole;
                float32                     _flattenHeight{ 0.0f };
                TerrainBrushTarget          _target{ TerrainBrushTarget::Height };
            };

            /** @brief 레이 위 점 @p t 가 지형 위로 얼마나 떠 있는지 봅니다. 지형 밖이면 false 입니다. */
            [[nodiscard]] static bool findSignedHeight( const GameObjectManager& manager, const Ray& ray, float32 t, float32& outAbove )
            {
                const float3      point    = ray.getPoint( t );
                TerrainComponent* pTerrain = TerrainComponent::findTerrainAt( manager, point._x, point._z );
                float32           height   = 0.0f;
                if ( pTerrain == nullptr || pTerrain->getHeightfield().findHeightAt( point._x, point._z, height ) == false )
                    return false;
                outAbove = point._y - height;
                return true;
            }

            /** @brief 레이를 전진시켜 처음 지형 아래로 들어가는 점을 찾고 이분법으로 다듬습니다. */
            static bool traceTerrain( const GameObjectManager& manager, const Ray& ray, float3& outHit )
            {
                float32 previousT     = 0.0f;
                float32 previousAbove = 0.0f;
                bool    bPrevious     = findSignedHeight( manager, ray, 0.0f, previousAbove );
                for ( float32 t = kMarchStep; t <= kMarchDistance; t += kMarchStep )
                {
                    float32 above = 0.0f;
                    if ( findSignedHeight( manager, ray, t, above ) == false )
                    {
                        bPrevious = false;
                        continue;
                    }
                    const bool bCrossed = above <= 0.0f && bPrevious && previousAbove > 0.0f;
                    if ( bCrossed )
                    {
                        float32 low  = previousT;
                        float32 high = t;
                        for ( uint32 step = 0; step < kRefineSteps; ++step )
                        {
                            const float32 middle      = ( low + high ) * 0.5f;
                            float32       middleAbove = 0.0f;
                            if ( findSignedHeight( manager, ray, middle, middleAbove ) && middleAbove > 0.0f )
                                low = middle;
                            else
                                high = middle;
                        }
                        outHit = ray.getPoint( high );
                        return true;
                    }
                    previousT     = t;
                    previousAbove = above;
                    bPrevious     = true;
                }
                return false;
            }

            /** @brief 지형 높이를 따라 반경 @p radius 의 원을 꺾은선 점(`kCircleSegment` + 1 개, 처음과 끝이 같다)으로 냅니다. */
            static void makeCircle( const GameObjectManager& manager, const float3& center, float32 radius, vector<float3>& outListPoint )
            {
                outListPoint.clear();
                for ( uint32 segment = 0; segment <= TerrainBrushViewModel::kCircleSegment; ++segment )
                {
                    const float32 angle = MathUtil::kTwoPi * static_cast<float32>( segment ) / static_cast<float32>( TerrainBrushViewModel::kCircleSegment );
                    float3        point{ center._x + std::cos( angle ) * radius, center._y, center._z + std::sin( angle ) * radius };
                    if ( const TerrainComponent* pTerrain = TerrainComponent::findTerrainAt( manager, point._x, point._z ) )
                    {
                        float32 height = 0.0f;
                        if ( pTerrain->getHeightfield().findHeightAt( point._x, point._z, height ) )
                            point._y = height;
                    }
                    point._y += kLift;
                    outListPoint.push_back( point );
                }
            }

            /** @brief 오브젝트의 지형입니다. 오브젝트가 사라졌거나 지형이 비었으면 nullptr 입니다. */
            static TerrainComponent* findTerrain( GameObjectHandle handle )
            {
                GameObject*       pObject  = editor::findGameObject( handle );
                TerrainComponent* pTerrain = pObject != nullptr ? pObject->getComponent<TerrainComponent>() : nullptr;
                return pTerrain != nullptr && pTerrain->getHeightfield().isValid() ? pTerrain : nullptr;
            }

            /** @brief 브러시 격자입니다. 높이는 샘플 격자, 구멍은 셀 중심 격자, 칠하기는 스플랫 텍셀 격자(텍셀 중심이 지형 가장자리에 맞는다)입니다. */
            static bool makeGrid( const TerrainHeightfield& heightfield, TerrainBrushTarget target, TerrainBrushGrid& outGrid )
            {
                outGrid._origin = float2{ heightfield.getOrigin()._x, heightfield.getOrigin()._z };
                if ( target != TerrainBrushTarget::LayerWeight )
                {
                    outGrid._cellSize   = heightfield.getCellSize();
                    outGrid._resolution = heightfield.getResolution();
                    if ( target == TerrainBrushTarget::Hole )
                        outGrid = TerrainBrush::makeHoleGrid( outGrid );
                    return true;
                }
                // 브러시는 정사각형 스플랫만 다룬다.
                const uint32 splatWidth = heightfield.getSplatWidth();
                if ( splatWidth < 2 || splatWidth != heightfield.getSplatHeight() )
                    return false;
                const float32 cells = static_cast<float32>( splatWidth - 1 );
                outGrid._cellSize   = float2{ heightfield.getSize()._x / cells, heightfield.getSize()._y / cells };
                outGrid._resolution = splatWidth;
                return true;
            }

            /** @brief 사각형 @p rect 안의 값을 전체 배열 @p listSource(너비 @p resolution)에서 꺼냅니다. */
            template <typename T>
            static void extractRect( const vector<T>& listSource, uint32 resolution, const TerrainSampleRect& rect, vector<T>& outList )
            {
                outList.clear();
                for ( uint32 z = rect._minZ; z <= rect._maxZ; ++z )
                {
                    for ( uint32 x = rect._minX; x <= rect._maxX; ++x )
                    {
                        outList.push_back( listSource[static_cast<size_t>( z ) * resolution + x] );
                    }
                }
            }

            /**
             * @brief 사각형 값 @p listRect 를 전체 배열 @p inoutListValue(너비 @p resolution)의 같은 위치에 넣습니다.
             * @return 사각형이 배열을 벗어나거나 값 수가 맞지 않으면(크기를 바꾼 지형) false 이고 아무것도 바꾸지 않습니다.
             */
            template <typename T>
            [[nodiscard]] static bool pasteRect( const vector<T>& listRect, uint32 resolution, const TerrainSampleRect& rect, vector<T>& inoutListValue )
            {
                const bool bInside   = rect.isEmpty() == false && rect._maxX < resolution && inoutListValue.size() >= static_cast<size_t>( rect._maxZ + 1 ) * resolution;
                const bool bCountFit = listRect.size() == static_cast<size_t>( rect._maxX - rect._minX + 1 ) * ( rect._maxZ - rect._minZ + 1 );
                if ( bInside == false || bCountFit == false )
                    return false;
                size_t index{ 0 };
                for ( uint32 z = rect._minZ; z <= rect._maxZ; ++z )
                {
                    for ( uint32 x = rect._minX; x <= rect._maxX; ++x )
                    {
                        inoutListValue[static_cast<size_t>( z ) * resolution + x] = listRect[index++];
                    }
                }
                return true;
            }

            /** @brief 지금 높이를 `.heightfield` 형식으로 쓸 자리에 씁니다(높이는 지형의 높이 범위로 양자화). 높이장이 없으면 `Failed` 입니다. */
            [[nodiscard]] static AssetWriteResult saveHeightfield( AssetWriter& writer, const TerrainComponent& terrain, const DiskPath& filePath )
            {
                const TerrainHeightfield& heightfield = terrain.getHeightfield();
                if ( heightfield.isValid() == false )
                    return AssetWriteResult::Failed;
                HeightfieldAsset data;
                TerrainHeightLayerStack::makeBaseHeightfieldAsset( terrain, data ); // 원본만 저장한다 — 높이 레이어(길 깎기)는 낸 쪽이 다시 덮는다
                return writer.saveAsset( filePath, data );
            }

            /** @brief 지금 CPU 가중치를 `.layerweights` 형식(`LayerWeightsAsset`)으로 쓸 자리에 씁니다. 가중치가 없으면 `Failed` 입니다. */
            [[nodiscard]] static AssetWriteResult saveSplat( AssetWriter& writer, const TerrainComponent& terrain, const DiskPath& filePath )
            {
                const TerrainHeightfield& heightfield = terrain.getHeightfield();
                if ( heightfield.getSplatWidth() == 0 )
                    return AssetWriteResult::Failed;
                LayerWeightsAsset data;
                data._width  = heightfield.getSplatWidth();
                data._height = heightfield.getSplatHeight();
                data._bytes  = heightfield.getSplatBytes();
                return writer.saveAsset( filePath, data );
            }
        };

        /**
         * @class TerrainBrushToolState
         * @brief 브러시 도구의 상태와 그 상태를 바꾸는 일(드래그 · 크기 바꾸기 · 저장 · 설정 창)입니다. 에디터 범위의 상태 저장소가 소유한다(`get`).
         */
        class TerrainBrushToolState
        {
        public:
            TerrainBrushToolState();

            /** @brief 지금 에디터 범위의 브러시 도구 상태입니다. */
            static TerrainBrushToolState& get() { return getEditorState<TerrainBrushToolState>(); }

            /** @brief 커서 레이로 지형을 맞추고 그릴 값을 모읍니다(`TerrainBrushViewModel::gather`). */
            void gather( const Ray* pRay, TerrainBrushViewState& outState )
            {
                outState._listCircle.clear();
                outState._listInnerCircle.clear();
                const GameObjectManager* pManager = editor::getActiveObjectManager();
                float3                   hit{};
                _bHit = ( pManager != nullptr && pRay != nullptr && TerrainBrushToolInternal::traceTerrain( *pManager, *pRay, hit ) ) ? SW_TRUE : SW_FALSE;
                if ( _bHit )
                {
                    const TerrainComponent* pHovered = TerrainComponent::findTerrainAt( *pManager, hit._x, hit._z );
                    if ( pHovered != nullptr && pHovered->getOwner() != nullptr )
                        _lastHovered = pHovered->getOwner()->getHandle();
                    TerrainBrushToolInternal::makeCircle( *pManager, hit, _options._radius, outState._listCircle );
                    const float32 inner = _options._radius * ( 1.0f - MathUtil::saturate( _options._falloff ) );
                    if ( inner > 0.0f )
                        TerrainBrushToolInternal::makeCircle( *pManager, hit, inner, outState._listInnerCircle );
                }
                const TerrainComponent* pResizeTarget = findResizeTarget();
                const uint32            current       = pResizeTarget != nullptr ? pResizeTarget->getHeightfield().getResolution() : 0u;
                if ( _resizeResolution == 0 || pResizeTarget == nullptr )
                    _resizeResolution = current;
                outState._hit                = hit;
                outState._bHit               = _bHit == SW_TRUE;
                outState._bEditable          = EditorPlaySessionSubsystem::allowsSceneEdits();
                outState._bStroking          = _bStroking == SW_TRUE;
                outState._bStrokeTargetAlive = _bStroking == SW_TRUE && TerrainBrushToolInternal::findTerrain( _stroke._object ) != nullptr;
                outState._bCanSave           = TerrainBrushToolInternal::findTerrain( _lastEdited ) != nullptr;
                outState._bUnsaved           = _bUnsaved == SW_TRUE;
                outState._currentResolution  = current;
                outState._resizeResolution   = _resizeResolution;
            }

            /** @brief 명령들을 차례로 적용합니다(`TerrainBrushViewModel::apply`). */
            void apply( const vector<TerrainBrushCommand>& listCommand )
            {
                // 칠하는 양은 세기 × 경과 시간입니다. 경과는 엔진 프레임의 실제 경과를 씁니다(씬 뷰 카메라와 같은 시계). ImGui 의 경과는 벽시계라
                // 고정 프레임 시간으로 도는 시나리오에서도 프레임 비용을 따라 바뀌고, 프레임이 빠른 Release 에서는 같은 드래그가 덜 칠합니다.
                const float32 deltaTime = editor::getSubsystem<GameTimeScaleSubsystem>().getUnscaledDeltaTime().count();
                for ( const TerrainBrushCommand& command : listCommand )
                {
                    switch ( command._kind )
                    {
                        case TerrainBrushCommandKind::Begin:
                        {
                            const GameObjectManager* pManager = editor::getActiveObjectManager();
                            TerrainComponent*        pTerrain = pManager != nullptr ? TerrainComponent::findTerrainAt( *pManager, command._hit._x, command._hit._z ) : nullptr;
                            if ( pTerrain != nullptr )
                                (void)beginStroke( *pTerrain, command._hit ); // 사본을 못 만들면 붓질 중이 되지 않아 뒤의 적용이 쉰다
                            break;
                        }
                        case TerrainBrushCommandKind::Apply:
                        {
                            TerrainComponent* pTerrain = _bStroking ? TerrainBrushToolInternal::findTerrain( _stroke._object ) : nullptr;
                            if ( pTerrain != nullptr )
                                applyStroke( *pTerrain, command._hit, deltaTime );
                            break;
                        }
                        case TerrainBrushCommandKind::End:
                            if ( _bStroking )
                                endStroke();
                            break;
                        case TerrainBrushCommandKind::Resize:
                        {
                            TerrainComponent* pTerrain = findResizeTarget();
                            if ( pTerrain != nullptr && _bStroking == SW_FALSE )
                                (void)resizeTerrain( *pTerrain, command._resolution ); // 실패는 지형이 알린다
                            break;
                        }
                        case TerrainBrushCommandKind::Save:
                            saveLastEdited();
                            break;
                    }
                }
            }

            void            setResizeResolution( uint32 resolution ) { _resizeResolution = resolution; }
            void            markActive( int32 uiFrame ) { _activeFrame = uiFrame; }
            optional<int32> getLastActiveFrame() const { return _activeFrame; }

            /** @brief 크기 바꾸기 대상이 받는 해상도를 모읍니다. 고를 수 있는 해상도는 청크 칸의 배수 + 1 가운데 `TerrainComponent::isResolutionUsable` 이 받는 것뿐이다. */
            void collectUsableResolutions( vector<uint32>& outListResolution ) const
            {
                outListResolution.clear();
                const TerrainComponent* pTerrain = findResizeTarget();
                for ( uint32 resolution = 2; pTerrain != nullptr && resolution <= TerrainBrushToolInternal::kMaxResolution; ++resolution )
                {
                    if ( pTerrain->isResolutionUsable( resolution ) )
                        outListResolution.push_back( resolution );
                }
            }

            TerrainBrushOptions& getOptions() { return _options; }

            /** @brief 되돌리기 자료의 한쪽(@p bAfter)을 지형에 다시 씁니다. 지형이 사라졌으면 아무것도 하지 않습니다. */
            static void applyRecord( const TerrainBrushToolInternal::EditRecord& record, bool bAfter )
            {
                TerrainComponent* pTerrain = TerrainBrushToolInternal::findTerrain( record._object );
                if ( pTerrain == nullptr )
                    return;
                // 크기가 바뀐 지형(다시 읽은 에셋 · 크기 바꾸기 뒤)이면 사각형이 맞지 않아 쓰지 않는다.
                const TerrainHeightfield& heightfield = pTerrain->getHeightfield();
                bool                      bWritten    = false;
                switch ( record._target )
                {
                    case TerrainBrushTarget::LayerWeight:
                    {
                        vector<SurfaceLayerWeights> listWeight;
                        bWritten = heightfield.readSplatWeights( listWeight ) &&
                                   TerrainBrushToolInternal::pasteRect( bAfter ? record._listWeightAfter : record._listWeightBefore, heightfield.getSplatWidth(), record._rect, listWeight ) &&
                                   pTerrain->writeLayerWeights( listWeight, record._rect );
                        break;
                    }
                    case TerrainBrushTarget::Hole:
                    {
                        vector<uint8> listHole;
                        bWritten = heightfield.readHoleCells( listHole ) &&
                                   TerrainBrushToolInternal::pasteRect( bAfter ? record._listHoleAfter : record._listHoleBefore, heightfield.getResolution() - 1, record._rect, listHole ) &&
                                   pTerrain->writeHoles( listHole, record._rect );
                        break;
                    }
                    case TerrainBrushTarget::Height:
                    {
                        vector<float32> listHeight = pTerrain->getBaseHeights();
                        bWritten                   = TerrainBrushToolInternal::pasteRect( bAfter ? record._listHeightAfter : record._listHeightBefore, heightfield.getResolution(), record._rect, listHeight ) &&
                                   pTerrain->writeHeights( listHeight, record._rect );
                        break;
                    }
                }
                if ( bWritten == false )
                {
                    SW_LOG_WARNING_ID( "TerrainBrushTool.TerrainEditNotUndone", "Terrain edit was not undone or redone - the terrain no longer has the edited size" );
                    return;
                }
                get()._bUnsaved = SW_TRUE;
            }

            /** @brief 크기 바꾸기 자료의 한쪽(@p bAfter)을 지형에 씁니다. 지형이 사라졌으면 아무것도 하지 않습니다. */
            static void applyResizeRecord( const TerrainBrushToolInternal::ResizeRecord& record, bool bAfter )
            {
                TerrainComponent* pTerrain = TerrainBrushToolInternal::findTerrain( record._object );
                if ( pTerrain == nullptr )
                    return;
                const bool bWritten = bAfter ? pTerrain->replaceHeightfield( record._resolutionAfter, record._listHeightAfter, record._listHoleAfter )
                                             : pTerrain->replaceHeightfield( record._resolutionBefore, record._listHeightBefore, record._listHoleBefore );
                if ( bWritten )
                    get()._bUnsaved = SW_TRUE;
            }

            [[nodiscard]] static bool readStrokeCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = static_cast<float64>( get()._strokeCount );
                return true;
            }

            [[nodiscard]] static bool readHit( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = get()._bHit ? 1.0 : 0.0;
                return true;
            }

            /** @brief 크기 바꾸기 대상 지형의 높이장 해상도입니다(대상이 없으면 0). 시나리오가 `terrain.resize` 가 받아들여졌는지 읽는다. */
            /** @brief 감시 값 `Editor.TerrainFoliageInstances` — 활성 씬의 폴리지 인스턴스 수입니다(칠하기 · 지우기가 배치에 닿았는지 본다). */
            [[nodiscard]] static bool readFoliageInstances( const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                uint64 count = 0;
                for ( const FoliageComponent* pFoliage : pManager->getComponentRegistry().getAll<FoliageComponent>() )
                {
                    count += pFoliage->getInstanceCount();
                }
                outValue = static_cast<float64>( count );
                return true;
            }

            [[nodiscard]] static bool readResolution( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const TerrainComponent* pTerrain = get().findResizeTarget();
                outValue                         = pTerrain != nullptr ? static_cast<float64>( pTerrain->getHeightfield().getResolution() ) : 0.0;
                return true;
            }

            /** @brief `terrain.brush <raise|lower|flatten|paint|smooth|hole|fill|erase> [radius] [strength] [layer]` — 시나리오가 브러시를 고정 값으로 맞춥니다. */
            static bool runBrush( const vector<string>& listArgument, string& outReply )
            {
                if ( listArgument.empty() || listArgument.size() > 4 )
                    return false;
                static constexpr auto kArrModeName = makeKeyedEnumTable<TerrainBrushMode, const utf8*>( {
                    {     TerrainBrushMode::Raise,   "raise"},
                    {     TerrainBrushMode::Lower,   "lower"},
                    {   TerrainBrushMode::Flatten, "flatten"},
                    {TerrainBrushMode::PaintLayer,   "paint"},
                    {    TerrainBrushMode::Smooth,  "smooth"},
                    {   TerrainBrushMode::CutHole,    "hole"},
                    {  TerrainBrushMode::FillHole,    "fill"},
                    {TerrainBrushMode::EraseLayer,   "erase"},
                } );
                TerrainBrushOptions   options      = get()._options;
                bool                  bKnownMode   = false;
                for ( const TerrainBrushMode mode : EnumRange<TerrainBrushMode>{} )
                {
                    if ( listArgument[0] == kArrModeName[mode] )
                    {
                        options._mode = mode;
                        bKnownMode    = true;
                    }
                }
                if ( bKnownMode == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "unknown brush mode '%#'", listArgument[0] );
                    outReply = string( replyBuilder.view() );
                    return false;
                }
                const bool bRadiusBad   = listArgument.size() > 1 && StringUtil::parseFloat( listArgument[1], options._radius ) == false;
                const bool bStrengthBad = listArgument.size() > 2 && StringUtil::parseFloat( listArgument[2], options._strength ) == false;
                float32    layer        = static_cast<float32>( options._layerIndex );
                const bool bLayerBad    = listArgument.size() > 3 && ( StringUtil::parseFloat( listArgument[3], layer ) == false || layer < 0.0f || layer >= static_cast<float32>( TerrainBrushToolInternal::kLayerCount ) );
                const bool bAnyBad      = bRadiusBad || bStrengthBad || bLayerBad;
                if ( bAnyBad )
                    return false;
                options._layerIndex = static_cast<uint32>( layer );
                get()._options      = options;
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "terrain brush %#", listArgument[0] );
                outReply = string( replyBuilder.view() );
                return true;
            }

            /** @brief `terrain.resize <resolution>` — 크기 바꾸기 대상 지형(`findResizeTarget`)을 새 해상도로 다시 표본화합니다(되돌리기 하나를 남긴다). */
            static bool runResize( const vector<string>& listArgument, string& outReply )
            {
                float32    value{ 0.0f };
                const bool bParsed = listArgument.size() == 1 && StringUtil::parseFloat( listArgument[0], value ) && value >= 2.0f;
                if ( bParsed == false )
                    return false;
                TerrainBrushToolState& state    = get();
                TerrainComponent*      pTerrain = state.findResizeTarget();
                if ( pTerrain == nullptr )
                {
                    outReply = "no terrain to resize (brush or hover a terrain first)";
                    return false;
                }
                const uint32 resolution = static_cast<uint32>( value );
                if ( state.resizeTerrain( *pTerrain, resolution ) == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "terrain resize to %# failed (resolution - 1 must be a multiple of the chunk cells)", listArgument[0] );
                    outReply = string( replyBuilder.view() );
                    return false;
                }
                state._resizeResolution = resolution;
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "terrain resized to %#", listArgument[0] );
                outReply = string( replyBuilder.view() );
                return true;
            }

        private:
            /** @brief 지형 @p terrain 을 해상도 @p resolution 으로 다시 표본화하고 되돌리기 하나(`Resize Terrain`)를 남깁니다. */
            bool resizeTerrain( TerrainComponent& terrain, uint32 resolution )
            {
                EditorTransaction                                  transaction; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
                const TerrainHeightfield&                          heightfield = terrain.getHeightfield();
                shared_ptr<TerrainBrushToolInternal::ResizeRecord> record      = make_shared<TerrainBrushToolInternal::ResizeRecord>();
                record->_object                                                = terrain.getOwner()->getHandle();
                record->_resolutionBefore                                      = heightfield.getResolution();
                record->_listHeightBefore                                      = terrain.getBaseHeights();
                record->_listHoleBefore                                        = heightfield.getHoleCells();
                if ( terrain.resampleHeightfield( resolution ) == false )
                    return false;
                record->_resolutionAfter = heightfield.getResolution();
                record->_listHeightAfter = terrain.getBaseHeights();
                record->_listHoleAfter   = heightfield.getHoleCells();
                transaction.push( SW_UNDO_STEP( TerrainBrushToolState::applyResizeRecord, *record, false ),
                                  SW_UNDO_STEP( TerrainBrushToolState::applyResizeRecord, *record, true ), "Resize Terrain" );
                _lastEdited = record->_object;
                _bUnsaved   = SW_TRUE;
                return true;
            }

            /** @brief 드래그를 시작합니다. 지형 값 전부를 사본과 편집 전 사본으로 복사합니다. */
            bool beginStroke( TerrainComponent& terrain, const float3& hit )
            {
                const TerrainBrushTarget          target      = TerrainBrush::getTarget( _options._mode );
                const TerrainHeightfield&         heightfield = terrain.getHeightfield();
                TerrainBrushToolInternal::Stroke& stroke      = _stroke;
                stroke                                        = TerrainBrushToolInternal::Stroke{};
                stroke._object                                = terrain.getOwner()->getHandle();
                stroke._target                                = target;
                stroke._flattenHeight                         = hit._y;
                switch ( target )
                {
                    case TerrainBrushTarget::LayerWeight:
                    {
                        if ( heightfield.readSplatWeights( stroke._listWeight ) == false )
                            return false;
                        stroke._listWeightBefore = stroke._listWeight;
                        break;
                    }
                    case TerrainBrushTarget::Hole:
                    {
                        if ( heightfield.readHoleCells( stroke._listHole ) == false )
                            return false;
                        stroke._listHoleBefore = stroke._listHole;
                        break;
                    }
                    case TerrainBrushTarget::Height:
                    {
                        stroke._listHeight       = terrain.getBaseHeights(); // 브러시는 원본을 고친다(높이 레이어는 그 위에 덮인다)
                        stroke._listHeightBefore = stroke._listHeight;
                        break;
                    }
                }
                _bStroking = SW_TRUE;
                return true;
            }

            /** @brief 이번 프레임의 브러시를 사본에 적용하고 바뀐 사각형만 지형에 씁니다. */
            void applyStroke( TerrainComponent& terrain, const float3& hit, float32 deltaTime )
            {
                TerrainBrushToolInternal::Stroke& stroke = _stroke;
                TerrainBrushGrid                  grid{};
                if ( TerrainBrushToolInternal::makeGrid( terrain.getHeightfield(), stroke._target, grid ) == false )
                    return;
                TerrainBrush::collectSamples( float2{ hit._x, hit._z }, grid, _options, _listSample );
                if ( _listSample.empty() )
                    return;
                TerrainSampleRect frameRect{};
                for ( const TerrainBrushSample& sample : _listSample )
                {
                    frameRect.include( sample._sampleX, sample._sampleZ );
                }
                bool bChanged = false;
                switch ( stroke._target )
                {
                    case TerrainBrushTarget::LayerWeight:
                    {
                        bChanged = TerrainBrush::applyLayerWeight( stroke._listWeight, grid._resolution, _listSample, _options, deltaTime ) &&
                                   terrain.writeLayerWeights( stroke._listWeight, frameRect );
                        break;
                    }
                    case TerrainBrushTarget::Hole:
                    {
                        bChanged = TerrainBrush::applyHole( stroke._listHole, grid._resolution, _listSample, _options ) && terrain.writeHoles( stroke._listHole, frameRect );
                        break;
                    }
                    case TerrainBrushTarget::Height:
                    {
                        bChanged = TerrainBrush::applyHeight( stroke._listHeight, grid._resolution, _listSample, _options, stroke._flattenHeight, deltaTime ) &&
                                   terrain.writeHeights( stroke._listHeight, frameRect );
                        break;
                    }
                }
                if ( bChanged == false )
                    return;
                stroke._rect.include( frameRect._minX, frameRect._minZ );
                stroke._rect.include( frameRect._maxX, frameRect._maxZ );
                _lastEdited = stroke._object;
                _bUnsaved   = SW_TRUE;
            }

            /** @brief 드래그를 마칩니다. 바뀐 것이 있으면 닿은 사각형의 전 · 후 값으로 되돌리기 하나를 남깁니다. */
            void endStroke()
            {
                EditorTransaction                 transaction; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
                TerrainBrushToolInternal::Stroke& stroke  = _stroke;
                const bool                        bRecord = stroke._rect.isEmpty() == false && TerrainBrushToolInternal::findTerrain( stroke._object ) != nullptr;
                if ( bRecord )
                {
                    shared_ptr<TerrainBrushToolInternal::EditRecord> record = make_shared<TerrainBrushToolInternal::EditRecord>();
                    record->_object                                         = stroke._object;
                    record->_rect                                           = stroke._rect;
                    record->_target                                         = stroke._target;
                    const TerrainHeightfield& hf                            = TerrainBrushToolInternal::findTerrain( stroke._object )->getHeightfield();
                    const utf8*               pName{ "Sculpt Terrain" };
                    switch ( stroke._target )
                    {
                        case TerrainBrushTarget::LayerWeight:
                        {
                            TerrainBrushToolInternal::extractRect( stroke._listWeightBefore, hf.getSplatWidth(), stroke._rect, record->_listWeightBefore );
                            TerrainBrushToolInternal::extractRect( stroke._listWeight, hf.getSplatWidth(), stroke._rect, record->_listWeightAfter );
                            pName = "Paint Terrain";
                            break;
                        }
                        case TerrainBrushTarget::Hole:
                        {
                            TerrainBrushToolInternal::extractRect( stroke._listHoleBefore, hf.getResolution() - 1, stroke._rect, record->_listHoleBefore );
                            TerrainBrushToolInternal::extractRect( stroke._listHole, hf.getResolution() - 1, stroke._rect, record->_listHoleAfter );
                            pName = "Paint Terrain Holes";
                            break;
                        }
                        case TerrainBrushTarget::Height:
                        {
                            TerrainBrushToolInternal::extractRect( stroke._listHeightBefore, hf.getResolution(), stroke._rect, record->_listHeightBefore );
                            TerrainBrushToolInternal::extractRect( stroke._listHeight, hf.getResolution(), stroke._rect, record->_listHeightAfter );
                            break;
                        }
                    }
                    transaction.push( SW_UNDO_STEP( TerrainBrushToolState::applyRecord, *record, false ),
                                      SW_UNDO_STEP( TerrainBrushToolState::applyRecord, *record, true ), pName );
                    ++_strokeCount;
                }
                stroke     = TerrainBrushToolInternal::Stroke{};
                _bStroking = SW_FALSE;
            }

            /** @brief 마지막으로 고친 지형의 높이장과 스플랫을 원래 에셋 경로에 씁니다. */
            void saveLastEdited()
            {
                TerrainComponent* pTerrain = TerrainBrushToolInternal::findTerrain( _lastEdited );
                if ( pTerrain == nullptr )
                    return;
                bool                     bSaved = false;
                AssetWriter              writer;
                const optional<DiskPath> heightfieldPath  = editor::getSubsystem<AssetPaths>().toDiskPath( pTerrain->getHeightfieldPath() ); // 쓰기다 - 읽기 해석이 아니라 쓸 자리
                const AssetWriteResult   heightfieldSaved = heightfieldPath.has_value() ? TerrainBrushToolInternal::saveHeightfield( writer, *pTerrain, *heightfieldPath ) : AssetWriteResult::Failed;
                if ( heightfieldSaved == AssetWriteResult::Failed ) // 거절은 문이 이미 알렸다
                    SW_LOG_ERROR_ID( "TerrainBrushTool.TerrainHeightfieldNotSaved", "Terrain heightfield '%#' was not saved", pTerrain->getHeightfieldPath().c_str() );
                bSaved = heightfieldSaved == AssetWriteResult::Written;
                if ( pTerrain->getLayerWeightsPath().empty() == false )
                {
                    const optional<DiskPath> splatPath  = editor::getSubsystem<AssetPaths>().toDiskPath( pTerrain->getLayerWeightsPath() );
                    const AssetWriteResult   splatSaved = splatPath.has_value() ? TerrainBrushToolInternal::saveSplat( writer, *pTerrain, *splatPath ) : AssetWriteResult::Failed;
                    if ( splatSaved == AssetWriteResult::Failed ) // 거절은 문이 이미 알렸다
                        SW_LOG_ERROR_ID( "TerrainBrushTool.TerrainSplatNotSaved", "Terrain splat '%#' was not saved", pTerrain->getLayerWeightsPath().c_str() );
                    bSaved = bSaved && splatSaved == AssetWriteResult::Written;
                }
                if ( bSaved )
                {
                    _bUnsaved = SW_FALSE;
                    SW_LOG_INFO_ID( "TerrainBrushTool.TerrainSaved", "Terrain saved: %#", pTerrain->getHeightfieldPath().c_str() );
                }
            }

            /** @brief 크기 바꾸기 대상입니다. 마지막으로 고친 지형, 없으면 마지막으로 브러시가 닿은 지형입니다. */
            TerrainComponent* findResizeTarget() const
            {
                TerrainComponent* pEdited = TerrainBrushToolInternal::findTerrain( _lastEdited );
                return pEdited != nullptr ? pEdited : TerrainBrushToolInternal::findTerrain( _lastHovered );
            }

        private:
            TerrainBrushOptions              _options;
            TerrainBrushToolInternal::Stroke _stroke;
            vector<TerrainBrushSample>       _listSample; ///< 프레임마다 지우고 채우는 재사용 버퍼(UI 스레드 하나만 쓴다)
            GameObjectHandle                 _lastEdited;
            GameObjectHandle                 _lastHovered;      ///< 마지막으로 브러시 레이가 닿은 지형(크기 바꾸기 대상의 다음 후보)
            uint32                           _resizeResolution; ///< 설정 창이 고른 새 해상도(0 이면 지금 해상도를 보인다)
            optional<int32>                  _activeFrame;      ///< 도구가 마지막으로 돈 UI 프레임(감시 값 `Editor.TerrainBrushToolActive`)
            uint32                           _strokeCount;
            uint8                            _bStroking : 1;
            uint8                            _bUnsaved  : 1;
            uint8                            _bHit      : 1;
        };

        TerrainBrushToolState::TerrainBrushToolState()
            : _options{}
            , _stroke{}
            , _listSample{}
            , _lastEdited{}
            , _lastHovered{}
            , _resizeResolution{ 0 }
            , _activeFrame{}
            , _strokeCount{ 0 }
            , _bStroking{ 0 }
            , _bUnsaved{ 0 }
            , _bHit{ 0 }
        {
        }

        /** @brief 붓질 기록을 되돌리기 단계 인자로 씁니다(`UndoStep` — 리로드를 넘는 데이터). */
        void writeUndoArgument( Archive& archive, const TerrainBrushToolInternal::EditRecord& record )
        {
            editor::writeUndoArgument( archive, record._object );
            editor::writeUndoArgument( archive, record._rect );
            editor::writeUndoArgument( archive, record._listHeightBefore );
            editor::writeUndoArgument( archive, record._listHeightAfter );
            editor::writeUndoArgument( archive, record._listWeightBefore );
            editor::writeUndoArgument( archive, record._listWeightAfter );
            editor::writeUndoArgument( archive, record._listHoleBefore );
            editor::writeUndoArgument( archive, record._listHoleAfter );
            editor::writeUndoArgument( archive, record._target );
        }

        [[nodiscard]] bool readUndoArgument( Archive& archive, TerrainBrushToolInternal::EditRecord& outRecord )
        {
            return editor::readUndoArgument( archive, outRecord._object ) && editor::readUndoArgument( archive, outRecord._rect ) && editor::readUndoArgument( archive, outRecord._listHeightBefore ) &&
                   editor::readUndoArgument( archive, outRecord._listHeightAfter ) && editor::readUndoArgument( archive, outRecord._listWeightBefore ) &&
                   editor::readUndoArgument( archive, outRecord._listWeightAfter ) && editor::readUndoArgument( archive, outRecord._listHoleBefore ) &&
                   editor::readUndoArgument( archive, outRecord._listHoleAfter ) && editor::readUndoArgument( archive, outRecord._target );
        }

        /** @brief 크기 바꾸기 기록을 되돌리기 단계 인자로 씁니다. */
        void writeUndoArgument( Archive& archive, const TerrainBrushToolInternal::ResizeRecord& record )
        {
            editor::writeUndoArgument( archive, record._object );
            editor::writeUndoArgument( archive, record._resolutionBefore );
            editor::writeUndoArgument( archive, record._resolutionAfter );
            editor::writeUndoArgument( archive, record._listHeightBefore );
            editor::writeUndoArgument( archive, record._listHeightAfter );
            editor::writeUndoArgument( archive, record._listHoleBefore );
            editor::writeUndoArgument( archive, record._listHoleAfter );
        }

        [[nodiscard]] bool readUndoArgument( Archive& archive, TerrainBrushToolInternal::ResizeRecord& outRecord )
        {
            return editor::readUndoArgument( archive, outRecord._object ) && editor::readUndoArgument( archive, outRecord._resolutionBefore ) &&
                   editor::readUndoArgument( archive, outRecord._resolutionAfter ) && editor::readUndoArgument( archive, outRecord._listHeightBefore ) &&
                   editor::readUndoArgument( archive, outRecord._listHeightAfter ) && editor::readUndoArgument( archive, outRecord._listHoleBefore ) &&
                   editor::readUndoArgument( archive, outRecord._listHoleAfter );
        }
    } // namespace

    void TerrainBrushViewModel::collectFoliageLayers( vector<TerrainBrushFoliageLayer>& outListLayer )
    {
        outListLayer.clear();
        const GameObjectManager* pManager = editor::getActiveObjectManager();
        if ( pManager == nullptr )
            return;
        for ( const FoliageComponent* pFoliage : pManager->getComponentRegistry().getAll<FoliageComponent>() )
        {
            const GameObject* pOwner = pFoliage->getOwner();
            for ( uint32 layerIndex = 0; layerIndex < pFoliage->getLayerCount(); ++layerIndex )
            {
                const FoliageLayer&                      layer = pFoliage->getLayer( layerIndex );
                StringBuilder<constant::buffer::kMax256> label;
                label.appendFormat( "%# / %#", pOwner != nullptr ? pOwner->getName().c_str() : "", layer._name );
                TerrainBrushFoliageLayer& row = outListLayer.emplace_back();
                row._label                    = string( label.view() );
                if ( layer._rule._densityLayerIndex >= 0 )
                    row._densityLayerIndex = static_cast<uint32>( layer._rule._densityLayerIndex );
            }
        }
    }

    void TerrainBrushViewModel::gather( const Ray* pRay, TerrainBrushViewState& outState )
    {
        TerrainBrushToolState::get().gather( pRay, outState );
    }

    void TerrainBrushViewModel::stepStroke( const TerrainBrushStrokeInput& input, vector<TerrainBrushCommand>& outListCommand )
    {
        if ( input._bUsable == false )
        {
            if ( input._bStroking )
                outListCommand.push_back( TerrainBrushCommand{ TerrainBrushCommandKind::End, float3{}, 0 } );
            return;
        }
        if ( input._bStroking )
        {
            if ( input._bStillDown == false )
                outListCommand.push_back( TerrainBrushCommand{ TerrainBrushCommandKind::End, float3{}, 0 } );
            else if ( input._bHit )
                outListCommand.push_back( TerrainBrushCommand{ TerrainBrushCommandKind::Apply, input._hit, 0 } );
            return;
        }
        if ( input._bPressed )
        {
            outListCommand.push_back( TerrainBrushCommand{ TerrainBrushCommandKind::Begin, input._hit, 0 } );
            outListCommand.push_back( TerrainBrushCommand{ TerrainBrushCommandKind::Apply, input._hit, 0 } );
        }
    }

    void TerrainBrushViewModel::apply( const vector<TerrainBrushCommand>& listCommand )
    {
        TerrainBrushToolState::get().apply( listCommand );
    }

    TerrainBrushOptions& TerrainBrushViewModel::getOptions()
    {
        return TerrainBrushToolState::get().getOptions();
    }

    void TerrainBrushViewModel::setResizeResolution( uint32 resolution )
    {
        TerrainBrushToolState::get().setResizeResolution( resolution );
    }

    void TerrainBrushViewModel::collectUsableResolutions( vector<uint32>& outListResolution )
    {
        TerrainBrushToolState::get().collectUsableResolutions( outListResolution );
    }

    void TerrainBrushViewModel::markActive( int32 uiFrame )
    {
        TerrainBrushToolState::get().markActive( uiFrame );
    }

    optional<int32> TerrainBrushViewModel::getLastActiveFrame()
    {
        return TerrainBrushToolState::get().getLastActiveFrame();
    }

    SW_AUTOMATION_WATCH( editorTerrainBrushStrokeCount, "Editor.TerrainBrushStrokeCount", "Terrain brush drags that finished and left an undo entry",
                         &TerrainBrushToolState::readStrokeCount, Simulation );
    SW_AUTOMATION_WATCH( editorTerrainBrushHit, "Editor.TerrainBrushHit", "1 when the mouse ray hit a terrain in the last terrain tool frame",
                         &TerrainBrushToolState::readHit, Simulation );
    SW_AUTOMATION_WATCH( editorTerrainFoliageInstances, "Editor.TerrainFoliageInstances", "Foliage instances of the active scene (painting the density layer plants and erases them)",
                         &TerrainBrushToolState::readFoliageInstances, Simulation );
    SW_AUTOMATION_WATCH( editorTerrainResolution, "Editor.TerrainResolution", "Height samples per side of the terrain the resize control targets (0 when there is none)",
                         &TerrainBrushToolState::readResolution, Simulation );
    SW_DEV_COMMAND( TerrainBrush, "terrain.brush", "terrain.brush <raise|lower|flatten|paint|smooth|hole|fill|erase> [radius] [strength] [layer]",
                    "Set the terrain brush of the scene view terrain tool", &TerrainBrushToolState::runBrush );
    SW_DEV_COMMAND( TerrainResize, "terrain.resize", "terrain.resize <resolution>", "Resample the last edited (or hovered) terrain to a new resolution, undoable",
                    &TerrainBrushToolState::runResize );
} // namespace sw::editor
