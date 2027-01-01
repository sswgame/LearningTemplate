/**
 * @file MeshModifierEditorSubsystem.cpp
 * @brief 메시 모디파이어 편집 세션을 구현합니다 — 대상 읽기, 되돌리기, CPU 미리보기, 사이드카 저장, 베이크, 씬 입력.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/MeshModifierEditorSubsystem.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Base/Workspace/Undo/EditSnapshotHistory.h"
#include "Editor/Base/Workspace/Undo/EditorDocument.h"
#include "Editor/Base/Workspace/Undo/EditorUndoHistorySubsystem.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Curve/SplinePath.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/Mesh/MeshTangentBuilder.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/MeshModifierHandle.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifier/GroupModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierGPUProgram.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierParamUtil.h"
#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"

namespace sw::editor
{
    namespace
    {
        struct MeshModifierEditorSubsystemInternal
        {
            static GameObject* findObjectByName( string_view name )
            {
                GameObjectManager* pManager = EditorSceneUtil::getActiveObjectManager();
                if ( pManager == nullptr || name.empty() )
                    return nullptr;
                return pManager->findGameObjectByName( hashed_string( name ) );
            }

            static float4x4 getWorldMatrix( const GameObject& object )
            {
                const SceneComponent* pScene = object.getComponent<SceneComponent>();
                return pScene != nullptr ? pScene->getWorldMatrix() : float4x4{};
            }

            /**
             * @brief 읽은 메시를 삼각형 목록(모서리마다 정점 · 스킨, 인덱스 0..n-1)으로 풉니다. 모디파이어 스택은 삼각형 목록을 받는다(`MeshModifierMesh` — 면 노멀이 삼각형마다다).
             * @details 모프 타깃은 베이크가 버리고(경고) 구간은 싣지 않으므로 풀지 않는다. 읽기가 번호 범위를 봤다.
             */
            static void expandToTriangleList( MeshAssetData& inoutData )
            {
                vector<MeshVertex>     listVertex;
                vector<MeshSkinVertex> listSkin;
                listVertex.reserve( inoutData._listIndex.size() );
                for ( const uint32 index : inoutData._listIndex )
                {
                    listVertex.push_back( inoutData._listVertex[index] );
                    if ( inoutData._listSkinVertex.empty() == false )
                        listSkin.push_back( inoutData._listSkinVertex[index] );
                }
                inoutData._listIndex      = MeshTangentBuilder::makeTriangleListIndices( static_cast<uint32>( listVertex.size() ) );
                inoutData._listVertex     = std::move( listVertex );
                inoutData._listSkinVertex = std::move( listSkin );
            }

            /** @brief 원본 정점을 스택이 받는 메시 @p inoutMesh 로 옮깁니다. 앞부분 캐시가 쥔 저장 공간을 다시 쓰도록 채워 넣는다. */
            static void fillSourceMesh( const vector<MeshVertex>& listSource, MeshModifierMesh& inoutMesh )
            {
                const size_t count = listSource.size();
                inoutMesh._listPosition.resize( count );
                inoutMesh._listNormal.resize( count );
                inoutMesh._listUV.resize( count );
                inoutMesh._listColor.resize( count );
                inoutMesh._listWeight.clear();
                for ( size_t index = 0; index < count; ++index )
                {
                    const MeshVertex& vertex       = listSource[index];
                    inoutMesh._listPosition[index] = vertex.getPosition();
                    inoutMesh._listNormal[index]   = vertex.getNormal();
                    inoutMesh._listUV[index]       = vertex.getUV();
                    inoutMesh._listColor[index]    = float4{ vertex._arrColor[0], vertex._arrColor[1], vertex._arrColor[2], vertex._arrColor[3] };
                }
            }

            /** @brief 원본 정점 @p listSource 에 스택 결과 @p mesh 의 위치 · 법선 · UV · 색을 덮은 정점을 @p outListVertex 에 채웁니다(베이크와 CPU 미리보기가 같이 쓴다). */
            static void fillVertices( const vector<MeshVertex>& listSource, const MeshModifierMesh& mesh, vector<MeshVertex>& outListVertex )
            {
                outListVertex = listSource;
                for ( size_t index = 0; index < outListVertex.size(); ++index )
                {
                    MeshVertex& vertex = outListVertex[index];
                    vertex.setPosition( mesh._listPosition[index] );
                    vertex.setNormal( mesh._listNormal[index] );
                    vertex.setUV( mesh._listUV[index] );
                    vertex.setColor( mesh._listColor[index] );
                }
            }

            /** @brief 켜진 모디파이어(묶음 안 포함) 중 정점 색을 칠하는 것이 있으면 true 입니다. */
            static bool hasColorPainter( const MeshModifierStack& stack )
            {
                for ( int32 index = 0; index < stack.getModifierCount(); ++index )
                {
                    const MeshModifier* pModifier = stack.findModifier( index );
                    if ( pModifier == nullptr || pModifier->isEnabled() == false )
                        continue;
                    const MeshModifierStack* pChild = pModifier->getGPUChildStack();
                    if ( pModifier->isVertexColorModifier() )
                        return true;
                    if ( pChild != nullptr && hasColorPainter( *pChild ) )
                        return true;
                }
                return false;
            }

            /** @brief 원본 정점에 스택 결과의 색만 덮은 정점을 @p outListVertex 에 채웁니다(GPU 가 위치 · 법선을 바꾸므로 나머지는 원본 그대로). */
            static void fillColoredVertices( const vector<MeshVertex>& listSource, const MeshModifierMesh& mesh, vector<MeshVertex>& outListVertex )
            {
                outListVertex = listSource;
                for ( size_t index = 0; index < outListVertex.size() && index < mesh._listColor.size(); ++index )
                {
                    outListVertex[index].setColor( mesh._listColor[index] );
                }
            }
        };

        /** @brief 시나리오(`mesh_modifiers.scenario.xml`)가 읽는 감시 값입니다. 세션이 없거나 대상이 없으면 값을 내지 않습니다. */
        struct MeshModifierEditorSubsystemWatches
        {
            static editor::MeshModifierEditorSubsystem* findSession()
            {
                editor::MeshModifierEditorSubsystem* pSession = editor::EditorSubsystem::findSubsystem<editor::MeshModifierEditorSubsystem>();
                return pSession != nullptr && pSession->hasTarget() ? pSession : nullptr;
            }

            static editor::MeshModifier* findSelected()
            {
                editor::MeshModifierEditorSubsystem* pSession = findSession();
                return pSession != nullptr ? pSession->getStack().findModifier( pSession->getSelectedIndex() ) : nullptr;
            }

            /** @brief 고른 모디파이어의 첫 @p type 매개변수 값입니다. 없으면 nullptr 입니다. */
            static const editor::MeshModifierParamValue* findSelectedParam( editor::MeshModifierParamType type )
            {
                const editor::MeshModifier* pModifier = findSelected();
                if ( pModifier == nullptr )
                    return nullptr;
                for ( uint32 index = 0; index < pModifier->getParamCount(); ++index )
                {
                    if ( pModifier->getParamDefs()[index]._type == type )
                        return &pModifier->getParamValue( index );
                }
                return nullptr;
            }

            [[nodiscard]] static bool readModifierCount( const GameObjectManager*, float64& outValue )
            {
                const editor::MeshModifierEditorSubsystem* pSession = findSession();
                outValue                                            = pSession != nullptr ? static_cast<float64>( pSession->getStack().getModifierCount() ) : 0.0;
                return true;
            }

            [[nodiscard]] static bool readGPUPreviewActive( const GameObjectManager*, float64& outValue )
            {
                const editor::MeshModifierEditorSubsystem* pSession = findSession();
                outValue                                            = pSession != nullptr && pSession->isGPUPreviewActive() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 고른 모디파이어의 기즈모 중심이 원본 상자 가운데(맞추기 직후 자리)에서 떨어진 거리입니다 — 손잡이를 끈 뒤 0 보다 커야 한다. */
            [[nodiscard]] static bool readSelectedCenterOffset( const GameObjectManager*, float64& outValue )
            {
                const editor::MeshModifierEditorSubsystem* pSession  = findSession();
                const editor::MeshModifier*                pModifier = findSelected();
                if ( pModifier == nullptr )
                    return false;
                outValue = static_cast<float64>( ( pModifier->getGizmo()._center - pSession->getSourceBounds().getCenter() ).getLength() );
                return true;
            }

            /** @brief 고른 모디파이어의 첫 매개변수 값(스칼라)입니다. 패널 입력이 값에 닿았는지 본다. */
            [[nodiscard]] static bool readSelectedFirstParam( const GameObjectManager*, float64& outValue )
            {
                const editor::MeshModifier* pModifier = findSelected();
                if ( pModifier == nullptr || pModifier->getParamCount() == 0 )
                    return false;
                outValue = static_cast<float64>( pModifier->getFloat( 0 ) );
                return true;
            }

            [[nodiscard]] static bool readNestedCount( const GameObjectManager*, float64& outValue )
            {
                editor::MeshModifier*        pModifier   = findSelected();
                const editor::GroupModifier* pDeformable = pModifier != nullptr ? pModifier->asGroup() : nullptr;
                if ( pDeformable == nullptr )
                    return false;
                outValue = static_cast<float64>( pDeformable->getStack().getModifierCount() );
                return true;
            }

            [[nodiscard]] static bool readCurveListKeyCount( const GameObjectManager*, float64& outValue )
            {
                const editor::MeshModifierParamValue* pValue = findSelectedParam( editor::MeshModifierParamType::CurveList );
                if ( pValue == nullptr )
                    return false;
                size_t keyCount = 0;
                for ( const editor::MeshModifierCurveItem& item : pValue->_listCurve )
                {
                    keyCount += item._curve._listKey.size();
                }
                outValue = static_cast<float64>( keyCount );
                return true;
            }

            [[nodiscard]] static bool readCurveListItemCount( const GameObjectManager*, float64& outValue )
            {
                const editor::MeshModifierParamValue* pValue = findSelectedParam( editor::MeshModifierParamType::CurveList );
                if ( pValue == nullptr )
                    return false;
                outValue = static_cast<float64>( pValue->_listCurve.size() );
                return true;
            }

            /** @brief 이름이 들어간(비지 않은) 참조 목록 항목 수입니다. */
            [[nodiscard]] static bool readReferenceListCount( const GameObjectManager*, float64& outValue )
            {
                const editor::MeshModifierParamValue* pValue = findSelectedParam( editor::MeshModifierParamType::ReferenceList );
                if ( pValue == nullptr )
                    return false;
                size_t count = 0;
                for ( const string& text : pValue->_listText )
                {
                    count += text.empty() ? 0u : 1u;
                }
                outValue = static_cast<float64>( count );
                return true;
            }
        };
    } // namespace

    /** @brief 앞부분 캐시 — 고른 모디파이어 앞까지 건 결과와, 그 결과를 정한 값(저장 글 · 시간 · 메시 변환)입니다. */
    class MeshModifierEditorSubsystem::PrefixCache final
    {
    public:
        PrefixCache()
            : _mesh{}
            , _listInputBounds{}
            , _listInputWeight{}
            , _key{}
            , _meshToWorld{}
            , _time{ 0.0f }
            , _end{ constant::InvalidIndex::kInt32 }
            , _meshBounds{}
        {
        }

        const MeshModifierMesh&        getMesh() const { return _mesh; }
        const vector<AABB>&            getInputBounds() const { return _listInputBounds; }
        const vector<vector<float32>>& getInputWeight() const { return _listInputWeight; }
        /** @brief 앞부분의 끝 번호입니다(-1 이면 캐시가 없다). */
        int32 getEnd() const { return _end; }

        /**
         * @brief @p listSource 에 @p stack 의 [0, @p end) 를 건 결과로 맞춥니다. 다시 걸었으면 true 입니다.
         * @param bStackChanged 스택 · 시간이 바뀌었을 수 있으면 true 입니다. false 면 @p end 가 그대로일 때 비교하지 않는다.
         */
        [[nodiscard]] bool update( const MeshModifierStack& stack, const vector<MeshVertex>& listSource, const MeshModifierEvaluation& evaluation, int32 end, bool bStackChanged )
        {
            if ( bStackChanged == false && end == _end )
                return false;
            // 앞부분의 결과는 앞부분 모디파이어 상태(저장 글) · 시간 · 메시 변환으로 정해진다. 셋이 같으면 다시 걸지 않는다
            // 열쇠를 못 만들면(잘못된 UTF-8) 같다고 보지 않고 매번 다시 건다.
            expected<string> key   = stack.makePrefixJSONText( end );
            const bool       bSame = key.has_value() && end == _end && *key == _key && evaluation._time == _time && evaluation._meshToWorld == _meshToWorld;
            if ( bSame )
                return false;
            _end         = end;
            _key         = key.has_value() ? std::move( *key ) : string{};
            _time        = evaluation._time;
            _meshToWorld = evaluation._meshToWorld;
            _meshBounds  = nullopt;
            MeshModifierEditorSubsystemInternal::fillSourceMesh( listSource, _mesh );
            _listInputBounds.clear();
            _listInputWeight.clear();
            MeshModifierEvaluation prefixEvaluation = evaluation;
            prefixEvaluation._pListInputBounds      = &_listInputBounds;
            prefixEvaluation._pListInputWeight      = &_listInputWeight;
            stack.applyRange( _mesh, prefixEvaluation, 0, end );
            return true;
        }

        /** @brief 앞부분 결과(고른 모디파이어의 입력)의 로컬 경계 상자입니다. 캐시를 다시 건 뒤 처음 물을 때만 센다. */
        const AABB& getOrCreateMeshBounds()
        {
            if ( _meshBounds.has_value() == false )
                _meshBounds = AABB::fromPoints( _mesh._listPosition );
            return *_meshBounds;
        }

    private:
        MeshModifierMesh        _mesh;
        vector<AABB>            _listInputBounds; ///< 앞부분을 거는 동안 모은 입력 상자(GPU 프로그램용)
        vector<vector<float32>> _listInputWeight; ///< 앞부분을 거는 동안 모은 모디파이어별 입력 가중치(GPU 프로그램의 정점별 세기 표)
        string                  _key;             ///< 앞부분 모디파이어의 한 줄 저장 글(`MeshModifierStack::makePrefixJSONText`)
        float4x4                _meshToWorld;
        float32                 _time;
        int32                   _end;
        optional<AABB>          _meshBounds; ///< 비면 아직 세지 않았다
    };

    /** @brief 셰이딩 미리보기 — 대상 메시 컴포넌트에 끼운 메시(GPU 변형 또는 CPU 결과)와 원래 메시입니다. */
    class MeshModifierEditorSubsystem::ShadedPreview final
    {
    public:
        ShadedPreview()
            : _gpuMesh{}
            , _cpuMesh{}
            , _originalMesh{}
            , _listGPUProgram{}
            , _listVertex{}
            , _gpuBlockingIndex{ constant::InvalidIndex::kInt32 }
            , _bGPUMeshColored{ SW_FALSE }
            , _bEnabled{ SW_TRUE }
            , _reserved{ 0 }
        {
        }

        bool  isEnabled() const { return _bEnabled; }
        bool  isGPUActive() const { return _originalMesh != nullptr && _gpuMesh != nullptr && _cpuMesh == nullptr; }
        int32 getGPUBlockingIndex() const { return _gpuBlockingIndex; }
        /** @brief 켜거나 끕니다. 끄면 @p pMeshComp 를 바로 원래 메시로 되돌리고, 켜면 다음 `update` 가 끼운다. */
        void setEnabled( bool bEnabled, MeshComponent* pMeshComp )
        {
            _bEnabled = bEnabled;
            if ( bEnabled == false )
                restore( pMeshComp );
        }
        /**
         * @brief 방금 건 CPU 적용으로 대상 @p pMeshComp 의 미리보기를 맞춥니다(GPU 로 못 옮기면 CPU 결과 메시를 끼운다).
         * @param listSource 원본 정점, @p mesh 는 거기에 @p stack 을 건 결과입니다.
         * @param evaluation 그 적용의 평가입니다. 모은 입력 상자 · 가중치(`_pListInputBounds` · `_pListInputWeight`)를 담고 있어야 한다.
         */
        void update( MeshComponent* pMeshComp, const MeshModifierStack& stack, const vector<MeshVertex>& listSource, const MeshModifierMesh& mesh, const MeshModifierEvaluation& evaluation );
        /** @brief 대상에 끼워 둔 미리보기 메시를 원래 메시로 되돌리고 미리보기 메시를 놓습니다. 대상이 지워졌으면(nullptr) 잡아 둔 포인터만 놓습니다. 켬 · 끔은 그대로다. */
        void clear( MeshComponent* pMeshComp )
        {
            restore( pMeshComp );
            _gpuMesh          = nullptr;
            _gpuBlockingIndex = constant::InvalidIndex::kInt32;
        }

    private:
        /** @brief 미리보기 메시 @p mesh 를 대상에 끼웁니다. 대상에 우리 것이 아닌 메시가 걸려 있으면 그것을 원래 메시로 잡아 둡니다. */
        void mount( MeshComponent& meshComp, const shared_ptr<Mesh>& mesh );
        void restore( MeshComponent* pMeshComp );
        bool isOurs( const shared_ptr<Mesh>& mesh ) const { return mesh != nullptr && ( mesh == _gpuMesh || mesh == _cpuMesh ); }

    private:
        shared_ptr<Mesh>       _gpuMesh;      ///< 레스트 정점 + GPU 모프(엔진이 만든 메시라 모듈이 내려가도 소멸 코드는 엔진에 있다)
        shared_ptr<Mesh>       _cpuMesh;      ///< CPU 결과 정점(GPU 로 못 옮기는 스택일 때만 있다)
        shared_ptr<Mesh>       _originalMesh; ///< 미리보기를 끼우기 전 대상 컴포넌트의 메시
        vector<float4>         _listGPUProgram;
        vector<MeshVertex>     _listVertex; ///< 미리보기 메시에 넘길 정점을 채우는 작업 목록(끄는 동안 프레임마다 다시 채운다)
        int32                  _gpuBlockingIndex;
        uint8                  _bGPUMeshColored : 1; ///< GPU 미리보기 메시의 정점 색을 Paint 결과로 덮었다(칠하는 스택이 아니게 되면 원본 색으로 되돌린다)
        uint8                  _bEnabled        : 1;
        [[maybe_unused]] uint8 _reserved        : 6;
    };

    void MeshModifierEditorSubsystem::ShadedPreview::update( MeshComponent* pMeshComp, const MeshModifierStack& stack, const vector<MeshVertex>& listSource, const MeshModifierMesh& mesh,
                                                             const MeshModifierEvaluation& evaluation )
    {
        (void)MeshModifierGPUProgram::canMake( stack, &_gpuBlockingIndex );
        if ( _bEnabled == false || pMeshComp == nullptr )
        {
            restore( pMeshComp );
            return;
        }
        // 텍스처를 읽는 모디파이어가 있으면 프로그램이 정점 UV 표를 싣는다(원본 UV 와 같다 - UV 를 바꾸는 모디파이어는 GPU 로 못 옮기는 쪽이다)
        const vector<float2>* pListUV = mesh.hasUV() ? &mesh._listUV : nullptr;
        if ( MeshModifierGPUProgram::tryMake( stack, evaluation, *evaluation._pListInputBounds, evaluation._pListInputWeight, static_cast<uint32>( mesh._listPosition.size() ), pListUV, _listGPUProgram ) )
        {
            // 정점 색을 칠하는 모디파이어(Paint 색 대상)가 있으면 GPU 메시의 정점 스트림 색을 CPU 결과로 덮는다 - 모프 풀은 위치 · 법선 · 탄젠트만 바꾸고 색은 정점 스트림에서 읽는다.
            // 메시 하나를 동적 메시로 만들어 두고 색만 갱신한다(모프의 레스트는 처음 정점 그대로다). 색을 안 칠하는 스택이 되면 원본 색으로 한 번 되돌린다.
            const bool bPaintsColor = MeshModifierEditorSubsystemInternal::hasColorPainter( stack );
            const bool bFresh       = _gpuMesh == nullptr;
            const bool bWriteColors = bFresh || bPaintsColor || _bGPUMeshColored;
            if ( bWriteColors )
            {
                shared_ptr<Mesh> gpuMesh = bFresh ? Mesh::create( MeshCPUAccess::Keep ) : _gpuMesh;
                if ( bPaintsColor )
                    MeshModifierEditorSubsystemInternal::fillColoredVertices( listSource, mesh, _listVertex );
                if ( gpuMesh->setDynamicVertices( bPaintsColor ? _listVertex : listSource ) == false )
                    return; // 빈 원본 - 그릴 것이 없다
                if ( bFresh )
                    gpuMesh->setGPUMorphEnabled( true );
                else if ( pMeshComp->getMesh() == gpuMesh )
                    pMeshComp->markMeshGeometryDirty();
                _gpuMesh         = std::move( gpuMesh );
                _bGPUMeshColored = bPaintsColor;
            }
            _gpuMesh->setGPUDeformProgram( _listGPUProgram );
            mount( *pMeshComp, _gpuMesh );
            _cpuMesh = nullptr;
            return;
        }
        // GPU 표에 없는 모디파이어가 있다 - 방금 건 CPU 결과를 정점으로 올린다. 동적 메시 하나를 두고 정점만 바꾼다(`Mesh::setDynamicVertices`)
        // - 끌기 중 프레임마다 메시를 새로 만들지 않는다. 원본이 삼각형 목록이라(`expandToTriangleList`) 인덱스가 그대로 맞는다.
        SW_PROFILE_SCOPE( "Editor.MeshModifiers.CPUMesh" );
        SW_PROFILE_COUNT( "Editor.MeshModifiers.CPUMeshVertices", static_cast<uint32>( mesh._listPosition.size() ) );
        MeshModifierEditorSubsystemInternal::fillVertices( listSource, mesh, _listVertex );
        const bool       bReuse  = _cpuMesh != nullptr && _cpuMesh->getVertexCount() == _listVertex.size();
        shared_ptr<Mesh> cpuMesh = bReuse ? _cpuMesh : Mesh::create( MeshCPUAccess::Keep );
        if ( cpuMesh->setDynamicVertices( _listVertex ) == false )
            return; // 빈 원본 - 그릴 것이 없다
        if ( pMeshComp->getMesh() == cpuMesh )
            pMeshComp->markMeshGeometryDirty();
        else
            mount( *pMeshComp, cpuMesh );
        _cpuMesh = std::move( cpuMesh );
    }

    void MeshModifierEditorSubsystem::ShadedPreview::mount( MeshComponent& meshComp, const shared_ptr<Mesh>& mesh )
    {
        const shared_ptr<Mesh>& current = meshComp.getMesh();
        if ( current == mesh )
            return;
        if ( isOurs( current ) == false )
            _originalMesh = current; // 처음 끼우거나, 그사이 누가 다른 메시를 걸었다
        meshComp.setMesh( mesh );
    }

    void MeshModifierEditorSubsystem::ShadedPreview::restore( MeshComponent* pMeshComp )
    {
        if ( _originalMesh == nullptr )
            return;
        // 그사이 누가 다른 메시를 걸었으면(메시 id 변경 · 되돌리기) 그쪽을 존중한다
        if ( pMeshComp != nullptr && isOurs( pMeshComp->getMesh() ) )
            pMeshComp->setMesh( _originalMesh );
        _originalMesh = nullptr;
        _cpuMesh      = nullptr;
    }

    /** @brief 선분 미리보기 — 스택 전체 결과와 고른 모디파이어까지의 결과, 그리고 둘의 월드 선분입니다. */
    class MeshModifierEditorSubsystem::SegmentPreview final
    {
    public:
        SegmentPreview()
            : _full{}
            , _stage{}
            , _stageIndex{ constant::InvalidIndex::kInt32 }
        {
        }

        /** @brief 전체 결과를 새로 걸 메시입니다(저장 공간을 다시 쓴다). 두 선분이 모두 낡은 것이 된다. */
        MeshModifierMesh& beginFullUpdate()
        {
            markStageDirty();
            _full._segmentMeshToWorld = nullopt;
            return _full._mesh;
        }
        const vector<float3>& getOrCreateFull( const float4x4& meshToWorld ) { return _full.getOrCreateSegments( meshToWorld ); }

        void markStageDirty() { _stageIndex = constant::InvalidIndex::kInt32; }
        /** @brief 앞부분 결과 @p prefixMesh 에 @p stack 의 @p index 번 모디파이어 하나만 더 건 결과의 선분입니다. */
        const vector<float3>& getOrCreateStage( const MeshModifierStack& stack, const MeshModifierMesh& prefixMesh, const MeshModifierEvaluation& evaluation, int32 index )
        {
            if ( _stageIndex != index )
            {
                _stageIndex = index;
                // 법선 재계산은 위치에 영향이 없어 건너뛴다(선만 그린다)
                _stage._mesh = prefixMesh;
                stack.applyRange( _stage._mesh, evaluation, index, index + 1 );
                _stage._segmentMeshToWorld = nullopt;
            }
            return _stage.getOrCreateSegments( evaluation._meshToWorld );
        }
        /** @brief 단계 선분을 비우고 그 빈 목록을 돌려줍니다(그릴 단계가 없다). */
        const vector<float3>& clearStage()
        {
            _stage._listSegment.clear();
            _stage._segmentMeshToWorld = nullopt;
            return _stage._listSegment;
        }

    private:
        struct Result
        {
            MeshModifierMesh   _mesh{};
            vector<float3>     _listSegment{};        ///< 월드 선분 끝점(둘씩)
            optional<float4x4> _segmentMeshToWorld{}; ///< 선분을 만든 메시 변환. 비면 결과가 바뀌어 다시 만들어야 한다

            const vector<float3>& getOrCreateSegments( const float4x4& meshToWorld );
        };

    private:
        Result _full;
        Result _stage;
        int32  _stageIndex; ///< 단계 결과를 만든 고른 번호(-1 이면 없거나 낡았다)
    };

    const vector<float3>& MeshModifierEditorSubsystem::SegmentPreview::Result::getOrCreateSegments( const float4x4& meshToWorld )
    {
        if ( _segmentMeshToWorld.has_value() && *_segmentMeshToWorld == meshToWorld )
            return _listSegment;
        _segmentMeshToWorld = meshToWorld;
        _listSegment.clear();
        const size_t triangleCount = _mesh._listPosition.size() / 3;
        if ( triangleCount == 0 )
            return _listSegment;
        const size_t stride = ( triangleCount + kMaxPreviewTriangleCount - 1 ) / kMaxPreviewTriangleCount;
        _listSegment.reserve( ( triangleCount / stride + 1 ) * 6 );
        for ( size_t triangle = 0; triangle < triangleCount; triangle += stride )
        {
            const float3 pointA = float3::transform( _mesh._listPosition[triangle * 3], meshToWorld );
            const float3 pointB = float3::transform( _mesh._listPosition[triangle * 3 + 1], meshToWorld );
            const float3 pointC = float3::transform( _mesh._listPosition[triangle * 3 + 2], meshToWorld );
            _listSegment.push_back( pointA );
            _listSegment.push_back( pointB );
            _listSegment.push_back( pointB );
            _listSegment.push_back( pointC );
            _listSegment.push_back( pointC );
            _listSegment.push_back( pointA );
        }
        return _listSegment;
    }

    /** @brief 격자 제어점 고름 — 고른 점과 그 주인 모디파이어, 함께 옮길 대칭 축입니다. */
    class MeshModifierEditorSubsystem::ControlPointSelection final
    {
    public:
        ControlPointSelection()
            : _selected{}
            , _ownerID{}
            , _mirrorAxis{ 0 }
            , _bMirrorEditing{ SW_FALSE }
            , _reserved{ 0 }
        {
        }

        /** @brief 지금 고른 모디파이어 @p pSelected 의 점이면 그 번호, 아니면 -1 입니다. */
        int32 get( const MeshModifier* pSelected ) const
        {
            const bool bSameOwner = pSelected != nullptr && _ownerID.isValid() && pSelected->getInstanceID() == _ownerID;
            return bSameOwner ? _selected.get() : ListSelection::kNone;
        }
        void select( const MeshModifier* pSelected, int32 index )
        {
            _selected.select( index );
            _ownerID = pSelected != nullptr ? pSelected->getInstanceID() : IdentityToken{};
        }
        void clear() { _selected.clear(); }

        bool   isMirrorEditing() const { return _bMirrorEditing; }
        void   setMirrorEditing( bool bMirrorEditing ) { _bMirrorEditing = bMirrorEditing; }
        uint32 getMirrorAxis() const { return _mirrorAxis; }
        void   setMirrorAxis( uint32 axisIndex ) { _mirrorAxis = axisIndex <= 2u ? axisIndex : 0u; }

    private:
        ListSelection          _selected;
        IdentityToken          _ownerID; ///< 점을 고를 때 고른 모디파이어의 인스턴스 토큰. 지운 뒤 같은 주소에 새 모디파이어가 나도, 다시 지은 스택이어도 갈린다
        uint32                 _mirrorAxis;
        uint8                  _bMirrorEditing : 1;
        [[maybe_unused]] uint8 _reserved       : 7;
    };

    expected<void> MeshModifierEditorSubsystem::setTargetFromSelection()
    {
        return setTarget( editor::EditorFocusUtil::getMainSceneSelection().getPrimaryObject() );
    }

    void MeshModifierEditorSubsystem::collectReferenceCandidates( const utf8* pRequiredComponentHint, vector<string>& outListName, bool& outbAnyMatch ) const
    {
        outListName.clear();
        outbAnyMatch                 = false;
        GameObjectManager*  pManager = EditorSceneUtil::getActiveObjectManager();
        vector<GameObject*> listObject;
        if ( pManager != nullptr )
            pManager->getAllGameObjects( DevSceneIterationAccess::getKey(), listObject );
        for ( const GameObject* pObject : listObject )
        {
            if ( pObject != nullptr && MeshModifierParamUtil::matchesComponentHint( *pObject, pRequiredComponentHint ) )
            {
                outbAnyMatch = true;
                break;
            }
        }
        for ( const GameObject* pObject : listObject )
        {
            if ( pObject == nullptr )
                continue;
            if ( outbAnyMatch && MeshModifierParamUtil::matchesComponentHint( *pObject, pRequiredComponentHint ) == false )
                continue;
            const utf8* pName = pObject->getName().c_str();
            if ( pName == nullptr || pName[0] == '\0' )
                continue; // 참조는 이름으로 찾으므로 이름 없는 오브젝트는 고를 수 없다
            outListName.emplace_back( pName );
        }
    }

    bool MeshModifierEditorSubsystem::tryPickSelectedReference( const utf8* pRequiredComponentHint, string& outName ) const
    {
        const GameObject* pObject = editor::EditorFocusUtil::getMainSceneSelection().getPrimaryObject();
        if ( pObject == nullptr )
        {
            SW_LOG_WARNING_ID( "MeshModifiersPanel.SelectObjectSceneFirst", "Select an object in the scene first" );
            return false;
        }
        if ( MeshModifierParamUtil::matchesComponentHint( *pObject, pRequiredComponentHint ) == false )
        {
            SW_LOG_WARNING_ID( "MeshModifiersPanel.ObjectNoComponent", "Object %# has no %# component", pObject->getName().c_str(), pRequiredComponentHint );
            return false;
        }
        outName = pObject->getName().c_str();
        return true;
    }

    MeshModifierEditorSubsystem::MeshModifierEditorSubsystem()
        : _stack{}
        , _bPreviewDirty{ SW_TRUE }
        , _bPreviewPlaying{ SW_FALSE }
        , _reserved{ 0 }
        , _pPrefixCache{ make_unique<PrefixCache>() }
        , _pShadedPreview{ make_unique<ShadedPreview>() }
        , _pSegmentPreview{ make_unique<SegmentPreview>() }
        , _pControlPoint{ make_unique<ControlPointSelection>() }
        , _listPreviewInputBounds{}
        , _listPreviewInputWeight{}
        , _sourceData{}
        , _listSourcePosition{}
        , _pDocument{ make_unique<EditorDocument>( EditorUndoHistorySubsystem::makeConfiguredLimit( editor::EditorSubsystem::getSubsystem<EditorToolDefaults>() ) ) }
        , _readWidgetInteraction{}
        , _meshPath{}
        , _sourceBounds{ AABB::empty() }
        , _target{}
        , _textureSampler{ editor::EditorSubsystem::getSubsystem<AssetPaths>() } // 표본은 작업 스레드에서 돈다 — 경로 상태는 만드는 여기(에디터 스레드)서 찾아 넘긴다
        , _modifierInputs{ *this }
        , _previewTime{ 0.0f }
        , _selectedIndex{}
    {
        // 스택 글의 되돌리기 기록은 문서가 저장한 글과 함께 든다
        _pDocument->getTextHistory().bind( SW_DELEGATE_LAMBDA( Delegate<string()>, [this]()
        {
            const expected<string> text = _stack.makeJSONText( JSONValue::kCompactIndent );
            if ( text.has_value() )
                return *text;
            // 스냅샷 형식이 글이라 실패를 실을 칸이 없다 — 빈 글은 `applyStackText` 가 거절해 이 단계의 되돌리기 · 다시 하기가 적용되지 않는다고 알린다
            SW_LOG_ERROR_ID( "MeshModifierEditorSubsystem.UndoSnapshotNotWritable", "Mesh modifier undo snapshot could not be written as JSON: %# - undoing this edit will be refused", text.error() );
            return string{};
        } ),
                                           SW_DELEGATE_LAMBDA( Delegate<bool( const string& )>, [this]( const string& text )
        { return applyStackText( text ); } ),
                                           SW_DELEGATE_METHOD( UndoRecorder::InteractionDelegate, &MeshModifierEditorSubsystem::readEditInteraction, this ) );
    }

    MeshModifierEditorSubsystem::~MeshModifierEditorSubsystem() = default;

    CommandStack& MeshModifierEditorSubsystem::getUndoStack()
    {
        return _pDocument->getStack();
    }

    expected<void> MeshModifierEditorSubsystem::setTarget( GameObject* pObject )
    {
        if ( isStackUnsaved() )
            return unexpected( Error{ Error::Type::AlreadyExists, "the mesh modifier stack has unsaved edits - save or revert it before picking another mesh", _meshPath } );
        if ( pObject == nullptr )
        {
            clearTarget();
            return unexpected( Error{ Error::Type::InvalidArgument, "no object to modify" } );
        }
        const MeshComponent* pMesh = pObject->getComponent<MeshComponent>();
        if ( pMesh == nullptr || MeshAssetFormat::isMeshAssetPath( pMesh->getMeshID() ) == false )
        {
            clearTarget();
            return unexpected( Error{ Error::Type::Unsupported, "the object has no mesh component with a .mesh asset" } );
        }
        MeshAssetData sourceData;
        if ( MeshAssetFormat::loadFromAsset( AssetID{ pMesh->getMeshID() }, sourceData ) == false )
        {
            clearTarget();
            return unexpected( Error{ Error::Type::ExternalFailure, "mesh modifier target could not be read", pMesh->getMeshID().c_str() } );
        }
        return setTargetData( pObject->getHandle(), pMesh->getMeshID().c_str(), std::move( sourceData ) );
    }

    expected<void> MeshModifierEditorSubsystem::setTargetData( GameObjectHandle target, string_view meshPath, MeshAssetData sourceData )
    {
        if ( isStackUnsaved() )
            return unexpected( Error{ Error::Type::AlreadyExists, "the mesh modifier stack has unsaved edits - save or revert it before picking another mesh", _meshPath } );
        clearTarget();
        _sourceData = std::move( sourceData );
        MeshModifierEditorSubsystemInternal::expandToTriangleList( _sourceData );
        _meshPath = string( meshPath );
        _target   = target;

        _listSourcePosition.reserve( _sourceData._listVertex.size() );
        for ( const MeshVertex& vertex : _sourceData._listVertex )
        {
            _listSourcePosition.push_back( vertex.getPosition() );
        }
        _sourceBounds                = AABB::fromPoints( _listSourcePosition );
        const expected<bool> sidecar = loadSidecar(); // 사이드카가 없으면 빈 스택으로 시작한다
        if ( sidecar.has_value() == false )
        {
            clearTarget();
            return unexpected( sidecar.error() );
        }
        markStackSaved(); // 사이드카가 없으면 빈 스택이 저장된 상태다
        markDirty();
        return {};
    }

    bool MeshModifierEditorSubsystem::isStackUnsaved() const
    {
        return hasTarget() && _pDocument->isUnsaved();
    }

    void MeshModifierEditorSubsystem::markStackSaved()
    {
        // 저장 글을 못 만들면(잘못된 UTF-8) 빈 글로 두고 미저장으로 본다 - 빈 글은 읽기가 거절해 저장 상태로 돌리기가 이유를 남긴다.
        // 끄는 구간을 쥐고 있으면 지금 판은 구간 앞의 것이라 저장 지점으로 삼지 않는다.
        EditSnapshotHistory<string>& history = _pDocument->getTextHistory();
        expected<string>             text    = _stack.makeJSONText( JSONValue::kCompactIndent );
        const bool                   bSaved  = text.has_value() && history.isHolding() == false;
        history.markSaved( text.has_value() ? std::move( *text ) : string{} );
        if ( bSaved )
            _pDocument->markSaved();
        else
            _pDocument->markUnsaved();
    }

    expected<string> MeshModifierEditorSubsystem::tryMakeSidecarText() const
    {
        if ( hasTarget() == false )
            return unexpected( Error{ Error::Type::NotFound, "no mesh is picked" } );
        return _stack.makeJSONText();
    }

    bool MeshModifierEditorSubsystem::restoreSidecarText( string_view text )
    {
        MeshModifierStack restored;
        if ( hasTarget() == false || restored.readJSONText( text ) == false )
            return false;
        applyEdit( [this, &restored]
        {
            _stack = std::move( restored );
            _selectedIndex.clamp( static_cast<size_t>( _stack.getModifierCount() ) );
        } );
        return true;
    }

    void MeshModifierEditorSubsystem::revertStackToSaved()
    {
        if ( hasTarget() == false || isStackUnsaved() == false )
            return;
        bool bRestored = false;
        applyEdit( [this, &bRestored]
        {
            bRestored = _stack.readJSONText( _pDocument->getTextHistory().getSaved() );
            _selectedIndex.clamp( static_cast<size_t>( _stack.getModifierCount() ) );
        } );
        if ( bRestored == false )
            SW_LOG_ERROR_ID( "MeshModifierEditorSubsystem.MeshModifierStackCould", "Mesh modifier stack of %# could not be restored to its saved state - undo brings the edits back", _meshPath.c_str() );
        else
            markStackSaved(); // 되돌리기 단계를 남겼지만 내용은 저장한 사이드카와 같다
    }

    void MeshModifierEditorSubsystem::shutdownSubsystem()
    {
        _pShadedPreview->clear( findTargetMesh() );
    }

    void MeshModifierEditorSubsystem::resetToFreshEditor()
    {
        clearTarget();
        _bPreviewPlaying = SW_FALSE;
        _previewTime     = 0.0f;
    }

    void MeshModifierEditorSubsystem::clearTarget()
    {
        _pShadedPreview->clear( findTargetMesh() ); // 옛 대상이 살아 있으면 원래 메시로 - 대상이 바뀌면 미리보기 메시도 새로 만든다
        _pPrefixCache    = make_unique<PrefixCache>();
        _pSegmentPreview = make_unique<SegmentPreview>();
        _pControlPoint->clear(); // 대칭 편집 설정은 대상이 바뀌어도 남는다
        _stack.clear();
        _sourceData = MeshAssetData{};
        _listSourcePosition.clear();
        _meshPath.clear();
        _sourceBounds = AABB::empty();
        _target       = GameObjectHandle{};
        _selectedIndex.clear();
        _pDocument->getTextHistory().reset( {} );
        _pDocument->markSaved();
        markDirty();
    }

    GameObject* MeshModifierEditorSubsystem::findTarget() const
    {
        return _target.isValid() ? EditorSceneUtil::findGameObject( _target ) : nullptr;
    }

    MeshComponent* MeshModifierEditorSubsystem::findTargetMesh() const
    {
        const GameObject* pObject = findTarget();
        return pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
    }

    void MeshModifierEditorSubsystem::flushEdit()
    {
        _pDocument->getTextHistory().flush();
    }

    bool MeshModifierEditorSubsystem::runEdit( const Delegate<bool()>& edit )
    {
        const bool bChanged = _pDocument->getTextHistory().getEditRecorder().edit( "Edit", [&edit]
        { return edit(); } );
        markDirty();
        return bChanged;
    }

    EditInteraction MeshModifierEditorSubsystem::readEditInteraction() const
    {
        if ( MeshModifierHandleCommand::isDragging() )
            return EditInteraction::Continuous;
        return _readWidgetInteraction.isBound() ? _readWidgetInteraction() : EditInteraction::Commit;
    }

    bool MeshModifierEditorSubsystem::applyStackText( const string& text )
    {
        if ( _stack.readJSONText( text ) == false ) // 스스로 만든 글이라 드물다. 실패하면 앞 스택 그대로다
            return false;
        _selectedIndex.clamp( static_cast<size_t>( _stack.getModifierCount() ) );
        markDirty();
        return true;
    }

    void MeshModifierEditorSubsystem::refreshPreview()
    {
        if ( needsPreviewRefresh() == false )
            return;
        _bPreviewDirty = SW_FALSE;
        // 구간 이름이 미리보기 비용의 측정 질문이 읽는 자리다: 스택 적용(CPU) → 셰이딩 미리보기 갱신(GPU 프로그램 또는 CPU 결과 메시).
        SW_PROFILE_SCOPE( "Editor.MeshModifiers.Refresh" );
        MeshModifierEvaluation evaluation = makeEvaluation();
        updatePrefixCache( evaluation, true );
        // 고른 모디파이어 앞까지는 캐시를 이어 쓰고 그 뒤만 다시 건다 - 끌기 · 입력 중에는 보통 고른 것만 바뀐다
        MeshModifierMesh& previewMesh = _pSegmentPreview->beginFullUpdate();
        previewMesh                   = _pPrefixCache->getMesh(); // 복사 대입이라 멤버가 쥔 저장 공간을 다시 쓴다
        _listPreviewInputBounds       = _pPrefixCache->getInputBounds();
        _listPreviewInputWeight       = _pPrefixCache->getInputWeight();
        evaluation._pListInputBounds  = &_listPreviewInputBounds; // GPU 프로그램이 싣는 입력 상자 - 이 적용에서 공짜로 모은다
        evaluation._pListInputWeight  = &_listPreviewInputWeight; // 모디파이어별 입력 가중치(정점별 세기 표) - 같은 적용에서 모은다
        {
            SW_PROFILE_SCOPE( "Editor.MeshModifiers.Apply" );
            _stack.applyRange( previewMesh, evaluation, _pPrefixCache->getEnd(), _stack.getModifierCount() );
            _stack.finishApply( previewMesh );
        }
        _pShadedPreview->update( findTargetMesh(), _stack, _sourceData._listVertex, previewMesh, evaluation );
    }

    MeshModifierEvaluation MeshModifierEditorSubsystem::makeEvaluation() const
    {
        MeshModifierEvaluation evaluation{};
        evaluation._meshToWorld  = computeMeshToWorld();
        evaluation._pInputs      = &_modifierInputs;
        evaluation._time         = _previewTime;
        evaluation._pTaskManager = editor::EditorSubsystem::findSubsystem<TaskSubsystem>(); // 변형 적용(미리보기 · 베이크)을 병렬로 돌린다
        // 나눠 걸어도 스택 입력은 원본 위치다(`MeshModifierStack::apply` 가 복사해 넘기는 것과 같은 값)
        if ( _stack.needsStackInputPosition() )
            evaluation._pListStackInputPosition = &_listSourcePosition;
        return evaluation;
    }

    void MeshModifierEditorSubsystem::updatePrefixCache( const MeshModifierEvaluation& evaluation, bool bStackChanged )
    {
        const int32 prefixEnd = MathUtil::clamp( _selectedIndex.get(), 0, _stack.getModifierCount() );
        if ( _pPrefixCache->update( _stack, _sourceData._listVertex, evaluation, prefixEnd, bStackChanged ) )
            _pSegmentPreview->markStageDirty();
    }

    void MeshModifierEditorSubsystem::setShadedPreviewEnabled( bool bEnabled )
    {
        if ( _pShadedPreview->isEnabled() == bEnabled )
            return;
        _pShadedPreview->setEnabled( bEnabled, findTargetMesh() );
        markDirty(); // 다음 refreshPreview 가 끼우거나 되돌린다
    }

    bool MeshModifierEditorSubsystem::isShadedPreviewEnabled() const
    {
        return _pShadedPreview->isEnabled();
    }

    bool MeshModifierEditorSubsystem::isGPUPreviewActive() const
    {
        return _pShadedPreview->isGPUActive();
    }

    int32 MeshModifierEditorSubsystem::getGPUPreviewBlockingIndex() const
    {
        return _pShadedPreview->getGPUBlockingIndex();
    }

    const vector<float3>& MeshModifierEditorSubsystem::getOrCreatePreviewSegments()
    {
        return _pSegmentPreview->getOrCreateFull( computeMeshToWorld() );
    }

    const vector<float3>& MeshModifierEditorSubsystem::getOrCreateStagePreviewSegments()
    {
        refreshPreview();
        const int32 lastIndex       = _selectedIndex.get();
        const bool  bNoNextModifier = hasTarget() == false || lastIndex < 0 || lastIndex + 1 >= _stack.getModifierCount();
        if ( bNoNextModifier )
            return _pSegmentPreview->clearStage();
        const MeshModifierEvaluation evaluation = makeEvaluation();
        updatePrefixCache( evaluation, false ); // 고른 번호만 바뀌었으면 앞부분 캐시를 그 번호로 옮긴다
        return _pSegmentPreview->getOrCreateStage( _stack, _pPrefixCache->getMesh(), evaluation, lastIndex );
    }

    const AABB& MeshModifierEditorSubsystem::updateSelectedModifierInputBounds()
    {
        refreshPreview();
        const int32 selectedIndex       = _selectedIndex.get();
        const bool  bNoPreviousModifier = hasTarget() == false || selectedIndex <= 0 || selectedIndex >= _stack.getModifierCount();
        if ( bNoPreviousModifier )
            return _sourceBounds; // 첫 모디파이어의 입력은 원본 그대로다
        // 고른 모디파이어의 입력 = 앞부분 캐시(앞 모디파이어까지 건 결과). 캐시가 다시 걸렸을 때만 상자를 다시 센다
        updatePrefixCache( makeEvaluation(), false );
        const AABB& inputBounds = _pPrefixCache->getOrCreateMeshBounds();
        return inputBounds.isValid() ? inputBounds : _sourceBounds;
    }

    float4x4 MeshModifierEditorSubsystem::computeMeshToWorld() const
    {
        const MeshComponent* pMesh = findTargetMesh();
        return pMesh != nullptr ? pMesh->getWorldMatrix() : float4x4{};
    }

    optional<DiskPath> MeshModifierEditorSubsystem::findSidecarPath() const
    {
        if ( hasTarget() == false )
            return nullopt;
        // 곁 파일은 아직 없을 수 있다 — 메시 파일(상대 키면 읽기가 고른 그 파일) 곁에 쓴다.
        const optional<DiskPath> meshPath = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( _meshPath );
        if ( meshPath.has_value() == false )
            return nullopt; // 이유는 toDiskPath 가 남겼다
        return FileUtil::toDiskPath( MeshModifierStack::makeSidecarPath( meshPath->str() ) );
    }

    bool MeshModifierEditorSubsystem::saveSidecar( AssetWriter& writer )
    {
        const optional<DiskPath> path = findSidecarPath();
        if ( path.has_value() == false )
            return false;
        const AssetWriteResult written = writer.saveAsset( *path, _stack );
        if ( written == AssetWriteResult::Refused )
            return false; // 문이 이미 알렸다
        if ( written == AssetWriteResult::Failed )
        {
            SW_LOG_ERROR_ID( "MeshModifierEditorSubsystem.FailedWriteMeshModifier", "Failed to write mesh modifier stack %#", path->c_str() );
            return false;
        }
        markStackSaved();
        SW_LOG_INFO_ID( "MeshModifierEditorSubsystem.MeshModifierStackSaved", "Mesh modifier stack saved to %#", path->c_str() );
        return true;
    }

    expected<bool> MeshModifierEditorSubsystem::loadSidecar()
    {
        if ( hasTarget() == false )
            return false;
        const optional<DiskPath> path = editor::EditorSubsystem::getSubsystem<AssetPaths>().findLooseFile( MeshModifierStack::makeSidecarPath( _meshPath ) );
        if ( path.has_value() == false )
            return false;
        // 기준은 읽기 앞에 재고 읽은 뒤에만 받는다 — 읽지 못한 문서를 기준으로 두면 밖에서 바뀜 검사가 그 문서를 덮는 저장을 막지 않는다.
        const AssetReadBaseline baseline{ *path };
        if ( _stack.loadFromFile( *path ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the mesh modifier stack file could not be read - fix or remove it before editing this mesh", path->str() } );
        _pDocument->getWriter().acceptRead( baseline );
        _selectedIndex.select( _stack.getModifierCount() > 0 ? 0 : ListSelection::kNone );
        markDirty();
        return true;
    }

    bool MeshModifierEditorSubsystem::reloadSidecar()
    {
        expected<bool> loaded = false;
        // 읽은 것이 없으면(문서가 없거나 못 읽음) 스택이 그대로라 되돌리기 단계를 올리지 않는다
        const bool bLoaded = runEdit( SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, &loaded]()
        {
            loaded = loadSidecar();
            return loaded.has_value() && *loaded;
        } ) );
        if ( loaded.has_value() == false )
            SW_LOG_WARNING_ID( "MeshModifierEditorSubsystem.MeshModifierStackCould2", "Mesh modifier stack %# could not be read", loaded.error().detail() );
        if ( bLoaded )
            markStackSaved(); // 단계가 올라간 뒤의 판이 저장 지점이다
        return bLoaded;
    }

    bool MeshModifierEditorSubsystem::bake( string* pOutPath ) const
    {
        if ( hasTarget() == false || _sourceData._listVertex.empty() )
            return false;
        MeshModifierMesh mesh{};
        MeshModifierEditorSubsystemInternal::fillSourceMesh( _sourceData._listVertex, mesh );
        _stack.apply( mesh, makeEvaluation() ); // 스택 입력 위치는 원본 위치라 `fillSourceMesh` 의 위치와 같다

        MeshAssetData baked{};
        MeshModifierEditorSubsystemInternal::fillVertices( _sourceData._listVertex, mesh, baked._listVertex );
        baked._listIndex      = _sourceData._listIndex;
        baked._listSkinVertex = _sourceData._listSkinVertex;
        baked._skinBinding    = _sourceData._skinBinding;
        if ( _sourceData._listMorphTarget.empty() == false )
            SW_LOG_WARNING_ID( "MeshModifierEditorSubsystem.MeshMorphTargetsThey", "Mesh '%#' has %# morph targets - they are dropped from the baked mesh", _meshPath.c_str(), _sourceData._listMorphTarget.size() );

        // 구운 메시도 원본 메시 파일 곁이다
        const optional<DiskPath> path = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( _meshPath ).transform( []( const DiskPath& meshPath )
        { return DiskPath{ FileUtil::toDiskPath( MeshModifierStack::makeBakedMeshPath( meshPath.str() ) ) }; } );
        AssetWriter              writer{ AssetWriteBaseline::None }; // 구운 메시는 연 문서가 아니다 — 읽기 전용만 본다
        const AssetWriteResult   saved = path.has_value() ? writer.save( *path, [&baked]( const AbsolutePath& writable )
        { return MeshAssetFormat::saveToFile( writable, baked ); } )
                                                          : AssetWriteResult::Failed;
        if ( saved == AssetWriteResult::Refused )
            return false; // 문이 이미 알렸다
        if ( saved == AssetWriteResult::Failed )
        {
            SW_LOG_ERROR_ID( "MeshModifierEditorSubsystem.FailedWriteBakedMesh", "Failed to write the baked mesh of '%#'", _meshPath.c_str() );
            return false;
        }
        SW_LOG_INFO_ID( "MeshModifierEditorSubsystem.BakedMeshWritten", "Baked mesh written to %#", path->c_str() );
        if ( pOutPath != nullptr )
            *pOutPath = editor::EditorSubsystem::getSubsystem<AssetPaths>().toAssetID( *path );
        return true;
    }

    int32 MeshModifierEditorSubsystem::getSelectedControlPoint() const
    {
        return _pControlPoint->get( _stack.findModifier( _selectedIndex.get() ) );
    }

    void MeshModifierEditorSubsystem::setSelectedControlPoint( int32 index )
    {
        _pControlPoint->select( _stack.findModifier( _selectedIndex.get() ), index );
    }

    bool MeshModifierEditorSubsystem::isMirrorEditing() const
    {
        return _pControlPoint->isMirrorEditing();
    }

    void MeshModifierEditorSubsystem::setMirrorEditing( bool bMirrorEditing )
    {
        _pControlPoint->setMirrorEditing( bMirrorEditing );
    }

    uint32 MeshModifierEditorSubsystem::getMirrorAxis() const
    {
        return _pControlPoint->getMirrorAxis();
    }

    void MeshModifierEditorSubsystem::setMirrorAxis( uint32 axisIndex )
    {
        _pControlPoint->setMirrorAxis( axisIndex );
    }

    void MeshModifierEditorSubsystem::setPreviewTime( float32 time )
    {
        if ( MathUtil::isFinite( time ) == false || time == _previewTime )
            return;
        _previewTime   = time;
        _bPreviewDirty = SW_TRUE;
    }

    void MeshModifierEditorSubsystem::advancePreviewTime( float32 deltaSeconds )
    {
        const bool bValidDelta = MathUtil::isFinite( deltaSeconds ) && deltaSeconds > 0.0f;
        const bool bAdvance    = _bPreviewPlaying && hasTarget() && bValidDelta;
        if ( bAdvance == false )
            return;
        // 시간 칸의 범위 [0, kMaxPreviewTimeSeconds] 안에서 되감아 돈다
        setPreviewTime( MathUtil::fmod( _previewTime + deltaSeconds, kMaxPreviewTimeSeconds.toSecondsFloat32() ) );
    }

    bool MeshModifierEditorSubsystem::tryGetWorldMatrix( string_view reference, float4x4& outMatrix ) const
    {
        const GameObject* pObject = MeshModifierEditorSubsystemInternal::findObjectByName( reference );
        if ( pObject == nullptr )
            return false;
        outMatrix = MeshModifierEditorSubsystemInternal::getWorldMatrix( *pObject );
        return true;
    }

    optional<MeshModifierCurve> MeshModifierEditorSubsystem::findCurve( string_view reference ) const
    {
        const GameObject*      pObject = MeshModifierEditorSubsystemInternal::findObjectByName( reference );
        const SplineComponent* pSpline = pObject != nullptr ? pObject->getComponent<SplineComponent>() : nullptr;
        if ( pSpline == nullptr || pSpline->getLocalPath().isValid() == false )
            return {};
        // 길이에는 오브젝트 스케일을 반영하지 않는다(편집 미리보기 근사)
        return MeshModifierCurve{ &pSpline->getLocalPath(), MeshModifierEditorSubsystemInternal::getWorldMatrix( *pObject ) };
    }

    bool MeshModifierEditorSubsystem::tryGetMeshTriangles( string_view reference, vector<float3>& outListPosition ) const
    {
        outListPosition.clear();
        const GameObject*    pObject = MeshModifierEditorSubsystemInternal::findObjectByName( reference );
        const MeshComponent* pMesh   = pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
        if ( pMesh == nullptr || MeshAssetFormat::isMeshAssetPath( pMesh->getMeshID() ) == false )
            return false;
        // 평가마다 파일을 읽지 않고 엔진 메시 캐시의 공유 메시를 CPU 정점을 쥔 채로 받는다 - 처음 한 번만 파일을 다시 읽고, 파일이 바뀌면 핫 리로드가 같은 메시를 고친다
        const shared_ptr<Mesh> pShared = MeshCache::load( pMesh->getMeshID(), MeshCPUAccess::Keep );
        if ( pShared == nullptr )
            return false;
        const vector<MeshVertex>& listVertex = pShared->getCPUView().getVertices();
        const float4x4            world      = pMesh->getWorldMatrix();
        outListPosition.reserve( pShared->getIndices().size() );
        for ( const uint32 index : pShared->getIndices() ) // 삼각형 꼭짓점마다 한 점(셋씩) — 메시를 만들 때 번호 범위를 봤다
        {
            outListPosition.push_back( float3::transform( listVertex[index].getPosition(), world ) );
        }
        return true;
    }

    SW_EDITOR_SUBSYSTEM( MeshModifierEditorSubsystem );

    SW_AUTOMATION_WATCH( meshModifierCount, "MeshModifiers.ModifierCount", "Modifiers in the mesh modifier stack (0 without a target)",
                         &MeshModifierEditorSubsystemWatches::readModifierCount, Simulation );
    SW_AUTOMATION_WATCH( meshModifierGPUPreview, "MeshModifiers.GPUPreviewActive", "1 when the target mesh is drawn by the GPU modifier program",
                         &MeshModifierEditorSubsystemWatches::readGPUPreviewActive, Render );
    SW_AUTOMATION_WATCH( meshModifierCenterOffset, "MeshModifiers.SelectedCenterOffset", "Distance of the selected modifier's gizmo center from the source bounds center",
                         &MeshModifierEditorSubsystemWatches::readSelectedCenterOffset, Simulation );
    SW_AUTOMATION_WATCH( meshModifierFirstParam, "MeshModifiers.SelectedFirstParam", "First (scalar) parameter of the selected modifier",
                         &MeshModifierEditorSubsystemWatches::readSelectedFirstParam, Simulation );
    SW_AUTOMATION_WATCH( meshModifierNestedCount, "MeshModifiers.NestedCount", "Nested modifiers of the selected Deformable", &MeshModifierEditorSubsystemWatches::readNestedCount, Simulation );
    SW_AUTOMATION_WATCH( meshModifierCurveListItems, "MeshModifiers.CurveListItemCount", "Items of the selected modifier's first curve list",
                         &MeshModifierEditorSubsystemWatches::readCurveListItemCount, Simulation );
    SW_AUTOMATION_WATCH( meshModifierCurveListKeys, "MeshModifiers.CurveListKeyCount", "Keys over all items of the selected modifier's first curve list",
                         &MeshModifierEditorSubsystemWatches::readCurveListKeyCount, Simulation );
    SW_AUTOMATION_WATCH( meshModifierReferenceList, "MeshModifiers.ReferenceListCount", "Named items of the selected modifier's first reference list",
                         &MeshModifierEditorSubsystemWatches::readReferenceListCount, Simulation );
} // namespace sw::editor
