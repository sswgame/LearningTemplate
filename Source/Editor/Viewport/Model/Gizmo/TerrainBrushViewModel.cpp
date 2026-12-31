#include "pch.h"

#include "Editor/Viewport/Model/Gizmo/TerrainBrushViewModel.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Ray.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"
#include "Dev/Tools/World/Interface/TerrainHeightLayerStack.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Asset/EditorFileTransaction.h"
#include "Editor/Base/Commands/EditorCommandInfo.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Commands/EditorEnumCommandFactory.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"
#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"
#include "Editor/Viewport/Model/Gizmo/TerrainBrush.h"

#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/World/Environment/Foliage/FoliageComponent.h"
#include "Engine/World/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/World/Environment/Terrain/LayerWeightsAsset.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <cmath>

namespace sw::editor
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kTerrainBrushField{};
        template <>
        constexpr PrivateField<&TerrainComponent::_heightfieldSourceHash> kTerrainBrushField<struct HeightfieldSourceHash>{};
        template <>
        constexpr PrivateField<&TerrainComponent::_layerWeightsSourceHash> kTerrainBrushField<struct LayerWeightsSourceHash>{};
        template <>
        constexpr PrivateField<&FoliageComponent::_instanceCount> kTerrainBrushField<struct FoliageInstanceCount>{};
    } // namespace

    /** @brief 이 번역 단위의 도움 형식 · 함수입니다. `TerrainBrushViewModel::State` 가 형식을 칸으로 쥐어 익명 이름 공간에 두지 않는다. */
    struct TerrainBrushViewModelInternal
    {
        static constexpr float32 kMarchStep       = 0.5f; ///< 레이 전진 간격(m)
        static constexpr float32 kMarchDistance   = 2000.0f;
        static constexpr float32 kUnboundedHeight = 1.0e7f;
        static constexpr uint32  kRefineSteps     = 10;
        static constexpr float32 kLift            = 0.05f; ///< 선이 지형에 묻히지 않게 띄우는 높이
        static constexpr uint32  kMaxResolution   = 4097;  ///< 해상도 고르기의 상한(4096 셀 + 1). 높이 배열이 1,600 만 샘플(64 MB)이다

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

            /** @brief 붓질 기록을 되돌리기 단계 인자로 씁니다(`UndoStep` — 리로드를 넘는 데이터). */
            void writeUndoArgument( Archive& archive ) const
            {
                editor::UndoStep::writeUndoArgument( archive, _object );
                editor::UndoStep::writeUndoArgument( archive, _rect );
                editor::UndoStep::writeUndoArgument( archive, _listHeightBefore );
                editor::UndoStep::writeUndoArgument( archive, _listHeightAfter );
                editor::UndoStep::writeUndoArgument( archive, _listWeightBefore );
                editor::UndoStep::writeUndoArgument( archive, _listWeightAfter );
                editor::UndoStep::writeUndoArgument( archive, _listHoleBefore );
                editor::UndoStep::writeUndoArgument( archive, _listHoleAfter );
                editor::UndoStep::writeUndoArgument( archive, _target );
            }

            [[nodiscard]] bool readUndoArgument( Archive& archive )
            {
                return editor::UndoStep::readUndoArgument( archive, _object ) && editor::UndoStep::readUndoArgument( archive, _rect ) && editor::UndoStep::readUndoArgument( archive, _listHeightBefore ) &&
                       editor::UndoStep::readUndoArgument( archive, _listHeightAfter ) && editor::UndoStep::readUndoArgument( archive, _listWeightBefore ) &&
                       editor::UndoStep::readUndoArgument( archive, _listWeightAfter ) && editor::UndoStep::readUndoArgument( archive, _listHoleBefore ) &&
                       editor::UndoStep::readUndoArgument( archive, _listHoleAfter ) && editor::UndoStep::readUndoArgument( archive, _target );
            }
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

            /** @brief 크기 바꾸기 기록을 되돌리기 단계 인자로 씁니다. */
            void writeUndoArgument( Archive& archive ) const
            {
                editor::UndoStep::writeUndoArgument( archive, _object );
                editor::UndoStep::writeUndoArgument( archive, _resolutionBefore );
                editor::UndoStep::writeUndoArgument( archive, _resolutionAfter );
                editor::UndoStep::writeUndoArgument( archive, _listHeightBefore );
                editor::UndoStep::writeUndoArgument( archive, _listHeightAfter );
                editor::UndoStep::writeUndoArgument( archive, _listHoleBefore );
                editor::UndoStep::writeUndoArgument( archive, _listHoleAfter );
            }

            [[nodiscard]] bool readUndoArgument( Archive& archive )
            {
                return editor::UndoStep::readUndoArgument( archive, _object ) && editor::UndoStep::readUndoArgument( archive, _resolutionBefore ) &&
                       editor::UndoStep::readUndoArgument( archive, _resolutionAfter ) && editor::UndoStep::readUndoArgument( archive, _listHeightBefore ) &&
                       editor::UndoStep::readUndoArgument( archive, _listHeightAfter ) && editor::UndoStep::readUndoArgument( archive, _listHoleBefore ) &&
                       editor::UndoStep::readUndoArgument( archive, _listHoleAfter );
            }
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
        [[nodiscard]] static bool tryGetSignedHeight( const GameObjectManager& manager, const Ray& ray, float32 t, float32& outAbove )
        {
            const float3      point    = ray.getPoint( t );
            TerrainComponent* pTerrain = TerrainComponent::findTerrainAt( manager, point._x, point._z );
            float32           height   = 0.0f;
            if ( pTerrain == nullptr || pTerrain->getHeightfield().tryGetHeightAt( point._x, point._z, height ) == false )
                return false;
            outAbove = point._y - height;
            return true;
        }

        /** @brief 씬 지형들이 덮는 XZ 범위를 담은 상자입니다(높이는 가두지 않는다 — 덮개가 높이 범위를 넘을 수 있다). 지형이 없으면 false 입니다. */
        [[nodiscard]] static bool tryComputeTerrainFootprint( const GameObjectManager& manager, float3& outMin, float3& outMax )
        {
            bool bFound = false;
            for ( const TerrainComponent* pTerrain : manager.getComponentRegistry().getAll<TerrainComponent>() )
            {
                const TerrainHeightfield& heightfield = pTerrain->getHeightfield();
                if ( heightfield.isValid() == false )
                    continue;
                const float3& origin = heightfield.getOrigin();
                const float2& size   = heightfield.getSize();
                outMin._x            = bFound ? MathUtil::min( outMin._x, origin._x ) : origin._x;
                outMin._z            = bFound ? MathUtil::min( outMin._z, origin._z ) : origin._z;
                outMax._x            = bFound ? MathUtil::max( outMax._x, origin._x + size._x ) : origin._x + size._x;
                outMax._z            = bFound ? MathUtil::max( outMax._z, origin._z + size._y ) : origin._z + size._y;
                bFound               = true;
            }
            outMin._y = -kUnboundedHeight;
            outMax._y = kUnboundedHeight;
            return bFound;
        }

        /** @brief 레이가 상자(@p boxMin ~ @p boxMax)를 지나는 구간만 전진시켜 처음 지형 아래로 들어가는 점을 찾고 이분법으로 다듬습니다. */
        static bool traceTerrain( const GameObjectManager& manager, const Ray& ray, const float3& boxMin, const float3& boxMax, float3& outHit )
        {
            float32 enterT  = 0.0f;
            float32 fromEnd = 0.0f;
            // 나가는 거리는 끝에서 거꾸로 쏜 광선이 들어오는 거리로 구한다.
            const Ray backward{ ray.getPoint( kMarchDistance ), ray._direction * -1.0f };
            if ( Ray::intersectAABB( ray, boxMin, boxMax, kMarchDistance, enterT ) == false || Ray::intersectAABB( backward, boxMin, boxMax, kMarchDistance, fromEnd ) == false )
                return false;
            const float32 endT          = MathUtil::min( kMarchDistance - fromEnd + kMarchStep, kMarchDistance );
            const int32   firstIndex    = static_cast<int32>( enterT / kMarchStep );
            float32       previousT     = static_cast<float32>( firstIndex ) * kMarchStep;
            float32       previousAbove = 0.0f;
            bool          bPrevious     = tryGetSignedHeight( manager, ray, previousT, previousAbove );
            for ( int32 tIndex = firstIndex + 1; static_cast<float32>( tIndex ) * kMarchStep <= endT; ++tIndex )
            {
                const float32 t     = static_cast<float32>( tIndex ) * kMarchStep;
                float32       above = 0.0f;
                if ( tryGetSignedHeight( manager, ray, t, above ) == false )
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
                        if ( tryGetSignedHeight( manager, ray, middle, middleAbove ) && middleAbove > 0.0f )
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
                float3        point{ center._x + MathUtil::cos( angle ) * radius, center._y, center._z + MathUtil::sin( angle ) * radius };
                if ( const TerrainComponent* pTerrain = TerrainComponent::findTerrainAt( manager, point._x, point._z ) )
                {
                    float32 height = 0.0f;
                    if ( pTerrain->getHeightfield().tryGetHeightAt( point._x, point._z, height ) )
                        point._y = height;
                }
                point._y += kLift;
                outListPoint.push_back( point );
            }
        }

        /** @brief 오브젝트의 지형입니다. 오브젝트가 사라졌거나 지형이 비었으면 nullptr 입니다. */
        static TerrainComponent* findTerrain( GameObjectHandle handle )
        {
            GameObject*       pObject  = editor::EditorSceneUtil::findGameObject( handle );
            TerrainComponent* pTerrain = pObject != nullptr ? pObject->getComponent<TerrainComponent>() : nullptr;
            return pTerrain != nullptr && pTerrain->getHeightfield().isValid() ? pTerrain : nullptr;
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

        /** @brief 저장할 지형 파일 하나입니다. */
        struct SaveFile
        {
            DiskPath      _path;
            vector<uint8> _bytes;
            uint64*       _pSourceHash{ nullptr }; ///< 지형이 읽은 그 파일의 내용 해시 칸(지형이 소유한다)
        };

        /**
         * @brief 에셋 @p asset 의 바이트를 쓸 자리와 함께 @p outListFile 에 더합니다. 쓸 자리를 모르거나 값이 형식에 맞지 않으면 오류를 남기고 false 입니다.
         * @param sourceHash 이 파일의 내용 해시를 든 `TerrainComponent` 의 칸
         */
        template <typename TAsset>
        [[nodiscard]] static bool tryAddSaveFile( const TAsset& asset, const string& assetPath, uint64& sourceHash, vector<SaveFile>& outListFile )
        {
            const optional<DiskPath> path = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( assetPath ); // 쓰기다 - 읽기 해석이 아니라 쓸 자리
            if ( path.has_value() == false || asset.isValid() == false )
            {
                SW_LOG_ERROR_ID( "TerrainBrushTool.TerrainFileNotSaved", "Terrain file '%#' was not saved", assetPath.c_str() );
                return false;
            }
            SaveFile& file = outListFile.emplace_back();
            file._path     = *path;
            asset.saveToMemory( file._bytes );
            file._pSourceHash = &sourceHash;
            return true;
        }

        /** @brief 지금 높이(높이 범위로 양자화) · 구멍과 가중치를 저장할 파일로 모읍니다. 하나라도 만들지 못하면 false 입니다. */
        [[nodiscard]] static bool collectSaveFiles( TerrainComponent& terrain, vector<SaveFile>& outListFile )
        {
            HeightfieldAsset heightfieldAsset;
            TerrainHeightLayerStack::makeBaseHeightfieldAsset( terrain, heightfieldAsset ); // 원본만 저장한다 — 높이 레이어(길 깎기)는 낸 쪽이 다시 덮는다
            if ( tryAddSaveFile( heightfieldAsset, terrain.getHeightfieldPath(), kTerrainBrushField<HeightfieldSourceHash>.edit( terrain ), outListFile ) == false )
                return false;
            if ( terrain.getLayerWeightsPath().empty() )
                return true;
            const TerrainHeightfield& heightfield = terrain.getHeightfield();
            LayerWeightsAsset         weights;
            weights._width  = heightfield.getSplatWidth();
            weights._height = heightfield.getSplatHeight();
            weights._bytes  = heightfield.getSplatBytes();
            return tryAddSaveFile( weights, terrain.getLayerWeightsPath(), kTerrainBrushField<LayerWeightsSourceHash>.edit( terrain ), outListFile );
        }
    };

    namespace
    {
        /** @brief 모드가 고치는 배열(`TerrainBrushTarget`)마다의 격자 · 드래그 사본 읽기 · 브러시 적용 · 되돌리기 자료 뽑기와 다시 쓰기입니다. */
        struct TerrainTargetOps
        {
            using Internal = TerrainBrushViewModelInternal;

            /** @brief 대상 하나의 구현입니다(함수 이름이 `TerrainTargetRow` 의 칸 이름이다). 대상을 더하면 아래에 특수화 하나를 더한다(사본 · 되돌리기 칸은 새 배열의 구현이다). */
            template <TerrainBrushTarget kTarget>
            struct Of;

            static bool tryMakeHeightGrid( const TerrainHeightfield& heightfield, TerrainBrush::Grid& outGrid )
            {
                outGrid._origin     = float2{ heightfield.getOrigin()._x, heightfield.getOrigin()._z };
                outGrid._cellSize   = heightfield.getCellSize();
                outGrid._resolution = heightfield.getResolution();
                return true;
            }
        };

        template <>
        struct TerrainTargetOps::Of<TerrainBrushTarget::Height> : TerrainTargetOps
        {
            static constexpr const utf8* kUndoName = "Sculpt Terrain";

            static bool tryMakeGrid( const TerrainHeightfield& heightfield, TerrainBrush::Grid& outGrid ) { return tryMakeHeightGrid( heightfield, outGrid ); }

            static bool beginStroke( TerrainComponent& terrain, Internal::Stroke& inoutStroke )
            {
                inoutStroke._listHeight       = terrain.getBaseHeights(); // 브러시는 원본을 고친다(높이 레이어는 그 위에 덮인다)
                inoutStroke._listHeightBefore = inoutStroke._listHeight;
                return true;
            }

            static bool applyStroke( TerrainComponent& terrain, Internal::Stroke& inoutStroke, uint32 resolution, const vector<TerrainBrushSample>& listSample,
                                     const TerrainBrushParams& params, const TerrainSampleRect& frameRect, float32 deltaTime )
            {
                return TerrainBrush::applyHeight( inoutStroke._listHeight, resolution, listSample, params, inoutStroke._flattenHeight, deltaTime ) &&
                       terrain.writeHeights( inoutStroke._listHeight, frameRect );
            }

            static void extractRecord( const Internal::Stroke& stroke, const TerrainHeightfield& heightfield, Internal::EditRecord& outRecord )
            {
                Internal::extractRect( stroke._listHeightBefore, heightfield.getResolution(), stroke._rect, outRecord._listHeightBefore );
                Internal::extractRect( stroke._listHeight, heightfield.getResolution(), stroke._rect, outRecord._listHeightAfter );
            }

            static bool pasteRecord( TerrainComponent& terrain, const Internal::EditRecord& record, bool bAfter )
            {
                vector<float32> listHeight = terrain.getBaseHeights();
                return Internal::pasteRect( bAfter ? record._listHeightAfter : record._listHeightBefore, terrain.getHeightfield().getResolution(), record._rect, listHeight ) &&
                       terrain.writeHeights( listHeight, record._rect );
            }
        };

        template <>
        struct TerrainTargetOps::Of<TerrainBrushTarget::LayerWeight> : TerrainTargetOps
        {
            static constexpr const utf8* kUndoName = "Paint Terrain";

            /** @brief 스플랫 텍셀 격자입니다. 텍셀 중심이 지형 가장자리에 맞고, 브러시는 정사각형 스플랫만 다룬다. */
            static bool tryMakeGrid( const TerrainHeightfield& heightfield, TerrainBrush::Grid& outGrid )
            {
                const uint32 splatWidth = heightfield.getSplatWidth();
                if ( splatWidth < 2 || splatWidth != heightfield.getSplatHeight() )
                    return false;
                const float32 cells = static_cast<float32>( splatWidth - 1 );
                outGrid._origin     = float2{ heightfield.getOrigin()._x, heightfield.getOrigin()._z };
                outGrid._cellSize   = float2{ heightfield.getSize()._x / cells, heightfield.getSize()._y / cells };
                outGrid._resolution = splatWidth;
                return true;
            }

            static bool beginStroke( TerrainComponent& terrain, Internal::Stroke& inoutStroke )
            {
                if ( terrain.getHeightfield().readSplatWeights( inoutStroke._listWeight ) == false )
                    return false;
                inoutStroke._listWeightBefore = inoutStroke._listWeight;
                return true;
            }

            static bool applyStroke( TerrainComponent& terrain, Internal::Stroke& inoutStroke, uint32 resolution, const vector<TerrainBrushSample>& listSample,
                                     const TerrainBrushParams& params, const TerrainSampleRect& frameRect, float32 deltaTime )
            {
                return TerrainBrush::applyLayerWeight( inoutStroke._listWeight, resolution, listSample, params, deltaTime ) &&
                       terrain.writeLayerWeights( inoutStroke._listWeight, frameRect );
            }

            static void extractRecord( const Internal::Stroke& stroke, const TerrainHeightfield& heightfield, Internal::EditRecord& outRecord )
            {
                Internal::extractRect( stroke._listWeightBefore, heightfield.getSplatWidth(), stroke._rect, outRecord._listWeightBefore );
                Internal::extractRect( stroke._listWeight, heightfield.getSplatWidth(), stroke._rect, outRecord._listWeightAfter );
            }

            static bool pasteRecord( TerrainComponent& terrain, const Internal::EditRecord& record, bool bAfter )
            {
                const TerrainHeightfield&   heightfield = terrain.getHeightfield();
                vector<SurfaceLayerWeights> listWeight;
                return heightfield.readSplatWeights( listWeight ) &&
                       Internal::pasteRect( bAfter ? record._listWeightAfter : record._listWeightBefore, heightfield.getSplatWidth(), record._rect, listWeight ) &&
                       terrain.writeLayerWeights( listWeight, record._rect );
            }
        };

        template <>
        struct TerrainTargetOps::Of<TerrainBrushTarget::Hole> : TerrainTargetOps
        {
            static constexpr const utf8* kUndoName = "Paint Terrain Holes";

            static bool tryMakeGrid( const TerrainHeightfield& heightfield, TerrainBrush::Grid& outGrid )
            {
                (void)tryMakeHeightGrid( heightfield, outGrid );
                outGrid = TerrainBrush::makeHoleGrid( outGrid );
                return true;
            }

            static bool beginStroke( TerrainComponent& terrain, Internal::Stroke& inoutStroke )
            {
                if ( terrain.getHeightfield().readHoleCells( inoutStroke._listHole ) == false )
                    return false;
                inoutStroke._listHoleBefore = inoutStroke._listHole;
                return true;
            }

            static bool applyStroke( TerrainComponent& terrain, Internal::Stroke& inoutStroke, uint32 resolution, const vector<TerrainBrushSample>& listSample,
                                     const TerrainBrushParams& params, const TerrainSampleRect& frameRect, float32 )
            {
                return TerrainBrush::applyHole( inoutStroke._listHole, resolution, listSample, params ) && terrain.writeHoles( inoutStroke._listHole, frameRect );
            }

            static void extractRecord( const Internal::Stroke& stroke, const TerrainHeightfield& heightfield, Internal::EditRecord& outRecord )
            {
                Internal::extractRect( stroke._listHoleBefore, heightfield.getResolution() - 1, stroke._rect, outRecord._listHoleBefore );
                Internal::extractRect( stroke._listHole, heightfield.getResolution() - 1, stroke._rect, outRecord._listHoleAfter );
            }

            static bool pasteRecord( TerrainComponent& terrain, const Internal::EditRecord& record, bool bAfter )
            {
                const TerrainHeightfield& heightfield = terrain.getHeightfield();
                vector<uint8>             listHole;
                return heightfield.readHoleCells( listHole ) &&
                       Internal::pasteRect( bAfter ? record._listHoleAfter : record._listHoleBefore, heightfield.getResolution() - 1, record._rect, listHole ) &&
                       terrain.writeHoles( listHole, record._rect );
            }
        };

        struct TerrainTargetRow
        {
            using Internal = TerrainBrushViewModelInternal;

            bool ( *_pTryMakeGrid )( const TerrainHeightfield& heightfield, TerrainBrush::Grid& outGrid );
            bool ( *_pBeginStroke )( TerrainComponent& terrain, Internal::Stroke& inoutStroke );
            bool ( *_pApplyStroke )( TerrainComponent& terrain, Internal::Stroke& inoutStroke, uint32 resolution, const vector<TerrainBrushSample>& listSample,
                                     const TerrainBrushParams& params, const TerrainSampleRect& frameRect, float32 deltaTime );
            void ( *_pExtractRecord )( const Internal::Stroke& stroke, const TerrainHeightfield& heightfield, Internal::EditRecord& outRecord );
            bool ( *_pPasteRecord )( TerrainComponent& terrain, const Internal::EditRecord& record, bool bAfter );
            const utf8* _pUndoName;
        };

        constexpr auto kArrTerrainTargetRow = EnumArray<TerrainBrushTarget, TerrainTargetRow>::makeEach( []( auto key )
        {
            using Target = TerrainTargetOps::Of<decltype( key )::value>;
            return TerrainTargetRow{ &Target::tryMakeGrid, &Target::beginStroke, &Target::applyStroke, &Target::extractRecord, &Target::pasteRecord, Target::kUndoName };
        } );
    } // namespace

    /** @brief 브러시 도구의 상태와 그 상태를 바꾸는 일(드래그 · 크기 바꾸기 · 저장)입니다. `TerrainBrushViewModel` 이 하나 쥔다. */
    struct TerrainBrushViewModel::State
    {
        TerrainBrushParams                    _params;
        AssetWriter                           _writer; ///< 지형 파일의 쓰기 문 — 거절한 내용을 기억해야 다시 저장이 덮어쓴다
        TerrainBrushViewModelInternal::Stroke _stroke;
        vector<TerrainBrushSample>            _listSample; ///< 프레임마다 지우고 채우는 재사용 버퍼(UI 스레드 하나만 쓴다)
        GameObjectHandle                      _lastEdited;
        GameObjectHandle                      _lastHovered;      ///< 마지막으로 브러시 레이가 닿은 지형(크기 바꾸기 대상의 다음 후보)
        uint32                                _resizeResolution; ///< 설정 창이 고른 새 해상도(0 이면 지금 해상도를 보인다)
        optional<int32>                       _activeFrame;      ///< 도구가 마지막으로 돈 UI 프레임(감시 값 `Editor.TerrainBrushToolActive`)
        uint32                                _strokeCount;
        Ray                                   _lastRay;    ///< 마지막으로 행진한 광선
        float3                                _lastBoxMin; ///< 그때의 지형 범위(지형을 옮기면 바뀐다)
        float3                                _lastBoxMax; ///< 그때의 지형 범위
        float3                                _lastHit;    ///< 그 광선이 닿은 점
        uint8                                 _bStroking : 1;
        uint8                                 _bUnsaved  : 1;
        uint8                                 _bHit      : 1;
        uint8                                 _bLastHit  : 1;
        uint64                                _lastSignature; ///< 그때의 `TerrainComponent::computeSceneEditSignature`(0 이면 행진한 적 없다)

        State();

        /** @brief 광선이 처음 닿는 지형 점을 구합니다. 광선과 지형이 그대로면 지난 결과를 다시 씁니다. */
        [[nodiscard]] bool traceCached( const GameObjectManager& manager, const Ray& ray, float3& outHit );

        /** @brief 되돌리기 자료의 한쪽(@p bAfter)을 지형에 다시 씁니다. 지형이 사라졌으면 아무것도 하지 않습니다. */
        static void applyRecord( const TerrainBrushViewModelInternal::EditRecord& record, bool bAfter )
        {
            TerrainComponent* pTerrain = TerrainBrushViewModelInternal::findTerrain( record._object );
            if ( pTerrain == nullptr )
                return;
            // 크기가 바뀐 지형(다시 읽은 에셋 · 크기 바꾸기 뒤)이면 사각형이 맞지 않아 쓰지 않는다.
            const bool bWritten = kArrTerrainTargetRow[record._target]._pPasteRecord( *pTerrain, record, bAfter );
            if ( bWritten == false )
            {
                SW_LOG_WARNING_ID( "TerrainBrushTool.TerrainEditNotUndone", "Terrain edit was not undone or redone - the terrain no longer has the edited size" );
                return;
            }
            editor::EditorSubsystem::getSubsystem<EditorViewportToolSubsystem>().getTerrainBrush().markUnsaved();
        }

        /** @brief 크기 바꾸기 자료의 한쪽(@p bAfter)을 지형에 씁니다. 지형이 사라졌으면 아무것도 하지 않습니다. */
        static void applyResizeRecord( const TerrainBrushViewModelInternal::ResizeRecord& record, bool bAfter )
        {
            TerrainComponent* pTerrain = TerrainBrushViewModelInternal::findTerrain( record._object );
            if ( pTerrain == nullptr )
                return;
            const bool bWritten = bAfter ? pTerrain->replaceHeightfield( record._resolutionAfter, record._listHeightAfter, record._listHoleAfter )
                                         : pTerrain->replaceHeightfield( record._resolutionBefore, record._listHeightBefore, record._listHoleBefore );
            if ( bWritten )
                editor::EditorSubsystem::getSubsystem<EditorViewportToolSubsystem>().getTerrainBrush().markUnsaved();
        }

        /** @brief 지형 @p terrain 을 해상도 @p resolution 으로 다시 표본화하고 되돌리기 하나(`Resize Terrain`)를 남깁니다. */
        bool resizeTerrain( TerrainComponent& terrain, uint32 resolution )
        {
            EditorTransaction                                       transaction;
            const TerrainHeightfield&                               heightfield = terrain.getHeightfield();
            shared_ptr<TerrainBrushViewModelInternal::ResizeRecord> record      = make_shared<TerrainBrushViewModelInternal::ResizeRecord>();
            record->_object                                                     = terrain.getOwner().getHandle();
            record->_resolutionBefore                                           = heightfield.getResolution();
            record->_listHeightBefore                                           = terrain.getBaseHeights();
            record->_listHoleBefore                                             = heightfield.getHoleCells();
            if ( terrain.resampleHeightfield( resolution ) == false )
                return false;
            record->_resolutionAfter = heightfield.getResolution();
            record->_listHeightAfter = terrain.getBaseHeights();
            record->_listHoleAfter   = heightfield.getHoleCells();
            transaction.pushSceneStep( SW_UNDO_STEP( State::applyResizeRecord, *record, false ),
                                       SW_UNDO_STEP( State::applyResizeRecord, *record, true ), "Resize Terrain" );
            _lastEdited = record->_object;
            _bUnsaved   = SW_TRUE;
            return true;
        }

        /** @brief 드래그를 시작합니다. 지형 값 전부를 사본과 편집 전 사본으로 복사합니다. */
        bool beginStroke( TerrainComponent& terrain, const float3& hit )
        {
            const TerrainBrushTarget               target = TerrainBrush::getTarget( _params._mode );
            TerrainBrushViewModelInternal::Stroke& stroke = _stroke;
            stroke                                        = TerrainBrushViewModelInternal::Stroke{};
            stroke._object                                = terrain.getOwner().getHandle();
            stroke._target                                = target;
            stroke._flattenHeight                         = hit._y;
            if ( kArrTerrainTargetRow[target]._pBeginStroke( terrain, stroke ) == false )
                return false;
            _bStroking = SW_TRUE;
            return true;
        }

        /** @brief 이번 프레임의 브러시를 사본에 적용하고 바뀐 사각형만 지형에 씁니다. */
        void applyStroke( TerrainComponent& terrain, const float3& hit, float32 deltaTime )
        {
            TerrainBrushViewModelInternal::Stroke& stroke = _stroke;
            TerrainBrush::Grid                     grid{};
            if ( kArrTerrainTargetRow[stroke._target]._pTryMakeGrid( terrain.getHeightfield(), grid ) == false )
                return;
            TerrainBrush::collectSamples( float2{ hit._x, hit._z }, grid, _params, _listSample );
            if ( _listSample.empty() )
                return;
            TerrainSampleRect frameRect{};
            for ( const TerrainBrushSample& sample : _listSample )
            {
                frameRect.include( sample._sampleX, sample._sampleZ );
            }
            const bool bChanged = kArrTerrainTargetRow[stroke._target]._pApplyStroke( terrain, stroke, grid._resolution, _listSample, _params, frameRect, deltaTime );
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
            EditorTransaction                      transaction;
            TerrainBrushViewModelInternal::Stroke& stroke  = _stroke;
            const bool                             bRecord = stroke._rect.isEmpty() == false && TerrainBrushViewModelInternal::findTerrain( stroke._object ) != nullptr;
            if ( bRecord )
            {
                shared_ptr<TerrainBrushViewModelInternal::EditRecord> record = make_shared<TerrainBrushViewModelInternal::EditRecord>();
                record->_object                                              = stroke._object;
                record->_rect                                                = stroke._rect;
                record->_target                                              = stroke._target;
                const TerrainHeightfield& hf                                 = TerrainBrushViewModelInternal::findTerrain( stroke._object )->getHeightfield();
                const TerrainTargetRow&   row                                = kArrTerrainTargetRow[stroke._target];
                row._pExtractRecord( stroke, hf, *record );
                transaction.pushSceneStep( SW_UNDO_STEP( State::applyRecord, *record, false ),
                                           SW_UNDO_STEP( State::applyRecord, *record, true ), row._pUndoName );
                ++_strokeCount;
            }
            stroke     = TerrainBrushViewModelInternal::Stroke{};
            _bStroking = SW_FALSE;
        }

        /** @brief 마지막으로 고친 지형의 높이장과 스플랫을 원래 에셋 경로에 씁니다. */
        void saveLastEdited()
        {
            TerrainComponent* pTerrain = TerrainBrushViewModelInternal::findTerrain( _lastEdited );
            if ( pTerrain != nullptr && saveTerrain( _writer, *pTerrain ) )
                _bUnsaved = SW_FALSE;
        }

        /** @brief 크기 바꾸기 대상입니다. 마지막으로 고친 지형, 없으면 마지막으로 브러시가 닿은 지형입니다. */
        TerrainComponent* findResizeTarget() const
        {
            TerrainComponent* pEdited = TerrainBrushViewModelInternal::findTerrain( _lastEdited );
            return pEdited != nullptr ? pEdited : TerrainBrushViewModelInternal::findTerrain( _lastHovered );
        }
    };

    TerrainBrushViewModel::State::State()
        : _params{}
        , _writer{ AssetWriteBaseline::Captured }
        , _stroke{}
        , _listSample{}
        , _lastEdited{}
        , _lastHovered{}
        , _resizeResolution{ 0 }
        , _activeFrame{}
        , _strokeCount{ 0 }
        , _lastRay{}
        , _lastBoxMin{}
        , _lastBoxMax{}
        , _lastHit{}
        , _bStroking{ 0 }
        , _bUnsaved{ 0 }
        , _bHit{ 0 }
        , _bLastHit{ 0 }
        , _lastSignature{ 0 }
    {
    }

    bool TerrainBrushViewModel::State::traceCached( const GameObjectManager& manager, const Ray& ray, float3& outHit )
    {
        float3 boxMin{};
        float3 boxMax{};
        if ( TerrainBrushViewModelInternal::tryComputeTerrainFootprint( manager, boxMin, boxMax ) == false )
            return false;
        const uint64 signature  = TerrainComponent::computeSceneEditSignature( manager );
        const bool   bSameRay   = _lastRay._origin == ray._origin && _lastRay._direction == ray._direction;
        const bool   bSameBox   = _lastBoxMin == boxMin && _lastBoxMax == boxMax;
        const bool   bSameScene = bSameBox && _lastSignature == signature;
        if ( bSameRay == false || bSameScene == false )
        {
            _lastRay       = ray;
            _lastBoxMin    = boxMin;
            _lastBoxMax    = boxMax;
            _lastSignature = signature;
            _bLastHit      = TerrainBrushViewModelInternal::traceTerrain( manager, ray, boxMin, boxMax, _lastHit ) ? SW_TRUE : SW_FALSE;
        }
        outHit = _lastHit;
        return _bLastHit;
    }

    void TerrainBrushViewModel::collectFoliageLayers( vector<FoliageLayer>& outListLayer )
    {
        outListLayer.clear();
        const GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        if ( pManager == nullptr )
            return;
        for ( const FoliageComponent* pFoliage : pManager->getComponentRegistry().getAll<FoliageComponent>() )
        {
            for ( uint32 layerIndex = 0; layerIndex < pFoliage->getLayerCount(); ++layerIndex )
            {
                const sw::FoliageLayer&                  layer = pFoliage->getLayer( layerIndex );
                StringBuilder<constant::buffer::kMax256> label;
                label.appendFormat( "%# / %#", pFoliage->getOwnerName().c_str(), layer._name );
                FoliageLayer& row = outListLayer.emplace_back();
                row._label        = label.toString();
                if ( layer._rule._densityLayerIndex >= 0 )
                    row._densityLayerIndex = static_cast<uint32>( layer._rule._densityLayerIndex );
            }
        }
    }

    TerrainBrushViewModel::TerrainBrushViewModel()
        : _pState{ make_unique<State>() }
    {
    }

    TerrainBrushViewModel::~TerrainBrushViewModel() = default;

    void TerrainBrushViewModel::gather( const Ray* pRay, DrawState& outState )
    {
        State& state = *_pState;
        outState._listCircle.clear();
        outState._listInnerCircle.clear();
        const GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        float3                   hit{};
        state._bHit = ( pManager != nullptr && pRay != nullptr && state.traceCached( *pManager, *pRay, hit ) ) ? SW_TRUE : SW_FALSE;
        if ( state._bHit )
        {
            const TerrainComponent* pHovered = TerrainComponent::findTerrainAt( *pManager, hit._x, hit._z );
            if ( pHovered != nullptr )
                state._lastHovered = pHovered->getOwner().getHandle();
            TerrainBrushViewModelInternal::makeCircle( *pManager, hit, state._params._radius, outState._listCircle );
            const float32 inner = state._params.getInnerRadius();
            if ( inner > 0.0f )
                TerrainBrushViewModelInternal::makeCircle( *pManager, hit, inner, outState._listInnerCircle );
        }
        const TerrainComponent* pResizeTarget = state.findResizeTarget();
        const uint32            current       = pResizeTarget != nullptr ? pResizeTarget->getHeightfield().getResolution() : 0u;
        if ( state._resizeResolution == 0 || pResizeTarget == nullptr )
            state._resizeResolution = current;
        outState._hit                = hit;
        outState._bHit               = state._bHit == SW_TRUE;
        outState._bEditable          = EditorPlaySessionSubsystem::getLiveState().allowsSceneEdits();
        outState._bStroking          = state._bStroking == SW_TRUE;
        outState._bStrokeTargetAlive = state._bStroking == SW_TRUE && TerrainBrushViewModelInternal::findTerrain( state._stroke._object ) != nullptr;
        outState._bCanSave           = TerrainBrushViewModelInternal::findTerrain( state._lastEdited ) != nullptr;
        outState._bUnsaved           = state._bUnsaved == SW_TRUE;
        outState._currentResolution  = current;
        outState._resizeResolution   = state._resizeResolution;
    }

    void TerrainBrushViewModel::stepStroke( const StrokeInput& input, vector<Command>& outListCommand )
    {
        if ( input._bUsable == false )
        {
            if ( input._bStroking )
                outListCommand.push_back( Command{ TerrainBrushCommandType::End, float3{}, 0 } );
            return;
        }
        if ( input._bStroking )
        {
            if ( input._bStillDown == false )
                outListCommand.push_back( Command{ TerrainBrushCommandType::End, float3{}, 0 } );
            else if ( input._bHit )
                outListCommand.push_back( Command{ TerrainBrushCommandType::Apply, input._hit, 0 } );
            return;
        }
        if ( input._bPressed )
        {
            outListCommand.push_back( Command{ TerrainBrushCommandType::Begin, input._hit, 0 } );
            outListCommand.push_back( Command{ TerrainBrushCommandType::Apply, input._hit, 0 } );
        }
    }

    bool TerrainBrushViewModel::saveTerrain( AssetWriter& writer, TerrainComponent& terrain )
    {
        vector<TerrainBrushViewModelInternal::SaveFile> listFile;
        if ( TerrainBrushViewModelInternal::collectSaveFiles( terrain, listFile ) == false )
            return false;
        vector<DiskPath> listPath;
        for ( const TerrainBrushViewModelInternal::SaveFile& file : listFile )
        {
            const uint64 sourceHash = *file._pSourceHash;
            if ( sourceHash == 0 && AssetWriter::validateCreate( file._path ) == false )
                return false; // 이 지형이 읽지 않은 파일이다
            writer.captureLoaded( file._path, sourceHash );
            listPath.push_back( file._path );
        }
        // 높이장과 가중치는 한 벌이다 — 하나라도 거절되면 둘 다 쓰지 않고, 쓰다가 지면 둘 다 되돌린다.
        if ( writer.validateSave( listPath ) == false )
            return false;
        EditorFileTransaction transaction{ EditorFileTransaction::getDefaultJournalRoot(), "save terrain" };
        if ( transaction.begin() == false )
            return false;
        bool bAllWritten = true;
        for ( const TerrainBrushViewModelInternal::SaveFile& file : listFile )
        {
            bAllWritten = bAllWritten && transaction.writeFile( writer, file._path, [&writer, &file]
            { return writer.writeBytes( file._path, file._bytes ); } );
        }
        if ( transaction.finish( bAllWritten ) != EditorFileTransaction::FinishResult::Committed )
        {
            SW_LOG_ERROR_ID( "TerrainBrushTool.TerrainSaveRolledBack", "Terrain '%#' was not saved - its files were rolled back", terrain.getHeightfieldPath().c_str() );
            return false;
        }
        // 커밋한 뒤에만 적는다 — 되돌린 파일의 해시가 기준이 되면 다음 저장이 자기 파일을 바깥 변경으로 본다.
        for ( const TerrainBrushViewModelInternal::SaveFile& file : listFile )
        {
            *file._pSourceHash = ContentHash::computeBytesHash( file._bytes );
        }
        SW_LOG_INFO_ID( "TerrainBrushTool.TerrainSaved", "Terrain saved: %#", terrain.getHeightfieldPath().c_str() );
        return true;
    }

    void TerrainBrushViewModel::apply( const vector<Command>& listCommand )
    {
        State& state = *_pState;
        // 칠하는 양은 세기 × 경과 시간입니다. 경과는 엔진 프레임의 실제 경과를 씁니다(씬 뷰 카메라와 같은 시계). ImGui 의 경과는 벽시계라
        // 고정 프레임 시간으로 도는 시나리오에서도 프레임 비용을 따라 바뀌고, 프레임이 빠른 Release 에서는 같은 드래그가 덜 칠합니다.
        const float32 deltaTime = editor::EditorSubsystem::getSubsystem<GameTimeScaleSubsystem>().getUnscaledDeltaTime().count();
        for ( const Command& command : listCommand )
        {
            switch ( command._type )
            {
                case TerrainBrushCommandType::Begin:
                {
                    const GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
                    TerrainComponent*        pTerrain = pManager != nullptr ? TerrainComponent::findTerrainAt( *pManager, command._hit._x, command._hit._z ) : nullptr;
                    if ( pTerrain != nullptr )
                        (void)state.beginStroke( *pTerrain, command._hit ); // 사본을 못 만들면 붓질 중이 되지 않아 뒤의 적용이 쉰다
                    break;
                }
                case TerrainBrushCommandType::Apply:
                {
                    TerrainComponent* pTerrain = state._bStroking ? TerrainBrushViewModelInternal::findTerrain( state._stroke._object ) : nullptr;
                    if ( pTerrain != nullptr )
                        state.applyStroke( *pTerrain, command._hit, deltaTime );
                    break;
                }
                case TerrainBrushCommandType::End:
                {
                    if ( state._bStroking )
                        state.endStroke();
                    break;
                }
                case TerrainBrushCommandType::Resize:
                {
                    TerrainComponent* pTerrain = state.findResizeTarget();
                    if ( pTerrain != nullptr && state._bStroking == SW_FALSE )
                        (void)state.resizeTerrain( *pTerrain, command._resolution ); // 실패는 지형이 알린다
                    break;
                }
                case TerrainBrushCommandType::Save:
                {
                    state.saveLastEdited();
                    break;
                }
            }
        }
    }

    TerrainBrushParams& TerrainBrushViewModel::getParams()
    {
        return _pState->_params;
    }

    void TerrainBrushViewModel::setResizeResolution( uint32 resolution )
    {
        _pState->_resizeResolution = resolution;
    }

    void TerrainBrushViewModel::collectUsableResolutions( vector<uint32>& outListResolution ) const
    {
        // 고를 수 있는 해상도는 청크 칸의 배수 + 1 가운데 `TerrainComponent::isResolutionUsable` 이 받는 것뿐이다.
        outListResolution.clear();
        const TerrainComponent* pTerrain = _pState->findResizeTarget();
        for ( uint32 resolution = 2; pTerrain != nullptr && resolution <= TerrainBrushViewModelInternal::kMaxResolution; ++resolution )
        {
            if ( pTerrain->isResolutionUsable( resolution ) )
                outListResolution.push_back( resolution );
        }
    }

    void TerrainBrushViewModel::markActive( int32 uiFrame )
    {
        _pState->_activeFrame = uiFrame;
    }

    optional<int32> TerrainBrushViewModel::getLastActiveFrame() const
    {
        return _pState->_activeFrame;
    }

    uint32 TerrainBrushViewModel::getStrokeCount() const
    {
        return _pState->_strokeCount;
    }

    bool TerrainBrushViewModel::isCursorOnTerrain() const
    {
        return _pState->_bHit == SW_TRUE;
    }

    uint32 TerrainBrushViewModel::getResizeTargetResolution() const
    {
        const TerrainComponent* pTerrain = _pState->findResizeTarget();
        return pTerrain != nullptr ? pTerrain->getHeightfield().getResolution() : 0u;
    }

    bool TerrainBrushViewModel::resizeTarget( uint32 resolution )
    {
        TerrainComponent* pTerrain = _pState->findResizeTarget();
        if ( pTerrain == nullptr || _pState->resizeTerrain( *pTerrain, resolution ) == false )
            return false;
        _pState->_resizeResolution = resolution;
        return true;
    }

    void TerrainBrushViewModel::markUnsaved()
    {
        _pState->_bUnsaved = SW_TRUE;
    }

    namespace
    {
        /** @brief 감시 값 · 개발 명령 진입점입니다. 지금 에디터 범위의 도구(`EditorViewportToolSubsystem::getTerrainBrush`)에 묻습니다. */
        struct TerrainBrushToolEntries
        {
            [[nodiscard]] static bool tryGetStrokeCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = static_cast<float64>( editor::EditorSubsystem::getSubsystem<EditorViewportToolSubsystem>().getTerrainBrush().getStrokeCount() );
                return true;
            }

            [[nodiscard]] static bool tryGetHit( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = editor::EditorSubsystem::getSubsystem<EditorViewportToolSubsystem>().getTerrainBrush().isCursorOnTerrain() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `Editor.TerrainFoliageInstances` — 활성 씬의 폴리지 인스턴스 수입니다(칠하기 · 지우기가 배치에 닿았는지 본다). */
            [[nodiscard]] static bool tryGetFoliageInstances( const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                uint64 count = 0;
                for ( const FoliageComponent* pFoliage : pManager->getComponentRegistry().getAll<FoliageComponent>() )
                {
                    count += kTerrainBrushField<FoliageInstanceCount>.read( *pFoliage );
                }
                outValue = static_cast<float64>( count );
                return true;
            }

            /** @brief 크기 바꾸기 대상 지형의 높이장 해상도입니다(대상이 없으면 0). 시나리오가 `terrain.resize` 가 받아들여졌는지 읽는다. */
            [[nodiscard]] static bool tryGetResolution( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = static_cast<float64>( editor::EditorSubsystem::getSubsystem<EditorViewportToolSubsystem>().getTerrainBrush().getResizeTargetResolution() );
                return true;
            }

            /** @brief `terrain.brush <TerrainBrushMode 열거자 이름> [radius] [strength] [layer]` — 시나리오가 브러시를 고정 값으로 맞춥니다. */
            static DevCommandResult runBrush( const vector<string>& listArgument )
            {
                TerrainBrushViewModel&           brush  = editor::EditorSubsystem::getSubsystem<EditorViewportToolSubsystem>().getTerrainBrush();
                TerrainBrushParams               params = brush.getParams();
                const optional<TerrainBrushMode> mode   = EnumNameCache::tryParseEnum<TerrainBrushMode>( listArgument[0] );
                if ( mode.has_value() )
                    params._mode = *mode;
                else
                    return DevCommandFailure::makeFormat( "unknown brush mode '%#' (TerrainBrushMode enumerator name, exact spelling)", listArgument[0] );
                const bool bRadiusBad   = listArgument.size() > 1 && StringUtil::parseFloat( listArgument[1], params._radius ) == false;
                const bool bStrengthBad = listArgument.size() > 2 && StringUtil::parseFloat( listArgument[2], params._strength ) == false;
                int32      layer        = static_cast<int32>( params._layerIndex );
                const bool bLayerBad    = listArgument.size() > 3 && DevCommandRegistrySubsystem::readIntArgument( listArgument[3], 0, static_cast<int32>( SurfaceLayerWeights::kLayerCount ) - 1, layer ) == false;
                const bool bAnyBad      = bRadiusBad || bStrengthBad || bLayerBad;
                if ( bAnyBad )
                    return DevCommandFailure::invalidArguments();
                params._layerIndex = static_cast<uint32>( layer );
                brush.getParams()  = params;
                return DevCommandReply::okFormat( "terrain brush %#", listArgument[0] );
            }

            /** @brief 지형 모드의 하위 도구를 고릅니다(열거자마다의 명령 `terrain.brush.<이름>`). */
            static void setBrushMode( TerrainBrushMode mode )
            {
                editor::EditorSubsystem::getSubsystem<EditorViewportToolSubsystem>().getTerrainBrush().getParams()._mode = mode;
            }

            /** @brief `terrain.resize <resolution>` — 크기 바꾸기 대상 지형을 새 해상도로 다시 표본화합니다(되돌리기 하나를 남긴다). */
            static DevCommandResult runResize( const vector<string>& listArgument )
            {
                // 설정 창과 같은 범위의 정수다 — 실수로 읽어 자르면 소수가 버려지고 40 억을 넘는 값은 uint32 로 바꿀 수 없다.
                int32      value{ 0 };
                const bool bParsed = DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 2, static_cast<int32>( TerrainBrushViewModelInternal::kMaxResolution ), value );
                if ( bParsed == false )
                    return DevCommandFailure::invalidArguments();
                TerrainBrushViewModel& brush = editor::EditorSubsystem::getSubsystem<EditorViewportToolSubsystem>().getTerrainBrush();
                if ( brush.getResizeTargetResolution() == 0 )
                    return DevCommandFailure::make( "no terrain to resize (brush or hover a terrain first)" );
                if ( brush.resizeTarget( static_cast<uint32>( value ) ) == false )
                    return DevCommandFailure::makeFormat( "terrain resize to %# failed (resolution - 1 must be a multiple of the chunk cells)", listArgument[0] );
                return DevCommandReply::okFormat( "terrain resized to %#", listArgument[0] );
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( editorTerrainBrushStrokeCount, "Editor.TerrainBrushStrokeCount", "Terrain brush drags that finished and left an undo entry",
                         &TerrainBrushToolEntries::tryGetStrokeCount, Simulation );
    SW_AUTOMATION_WATCH( editorTerrainBrushHit, "Editor.TerrainBrushHit", "1 when the mouse ray hit a terrain in the last terrain tool frame",
                         &TerrainBrushToolEntries::tryGetHit, Simulation );
    SW_AUTOMATION_WATCH( editorTerrainFoliageInstances, "Editor.TerrainFoliageInstances", "Foliage instances of the active scene (painting the density layer plants and erases them)",
                         &TerrainBrushToolEntries::tryGetFoliageInstances, Simulation );
    SW_AUTOMATION_WATCH( editorTerrainResolution, "Editor.TerrainResolution", "Height samples per side of the terrain the resize control targets (0 when there is none)",
                         &TerrainBrushToolEntries::tryGetResolution, Simulation );
    // 지형 모드가 활성인 동안만 켜지는 키라 팔레트에는 놓지 않는다(다른 모드에서 고르면 아무것도 보이지 않는다).
    SW_EDITOR_REGISTER( EditorCommandRegistration, TerrainBrushMode,
                        EditorEnumCommandFactory::make<&TerrainBrushToolEntries::setBrushMode>(
                            "terrain.brush", EditorCommandInfo( "Terrain", SW_EDITOR_ICON_NAME( "Heightfield" ) ).inScope( EditorKeyScope::mode( TerrainBrushViewModel::kModeID ) ).hiddenInPalette() ) );
    SW_DEV_COMMAND( TerrainBrush, "terrain.brush", "terrain.brush <TerrainBrushMode> [radius] [strength] [layer]",
                    "Set the terrain brush of the scene view terrain tool", &TerrainBrushToolEntries::runBrush );
    SW_DEV_COMMAND( TerrainResize, "terrain.resize", "terrain.resize <resolution>", "Resample the last edited (or hovered) terrain to a new resolution, undoable",
                    &TerrainBrushToolEntries::runResize );
} // namespace sw::editor
