#include "pch.h"

#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Rendering/Graphics/Diagnostics/GPUMessageChannel.h"
#include "Engine/Rendering/Graphics/Diagnostics/RenderDiagnostics.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderMessageText.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderStage.h"
#include "Engine/Rendering/Renderer/Pipeline/GBufferLayout.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Config/EngineDefaultSettings.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 엔진 기본 에셋의 경로 칸 @p name 입니다. 그 이름의 칸이 없거나 경로 칸이 아니면 nullptr 입니다.
         * @details 줄의 `_defaultShader` 를 푸는 이름 등록부는 리플렉션이다 — 칸의 `PROPERTY` 가 곧 등록이라 따로 적는 이름 표가 없다.
         *          경로 칸인지는 같은 형식의 다른 칸(`_defaultMaterial`)과 형식 이름을 견줘 본다(형식 이름을 글로 적지 않는다).
         */
        const PropertyInfo* findDefaultAssetPathProperty( const hashed_string& name )
        {
            const TypeInfo* const pType = EngineDefaultAssets::StaticType();
            if ( pType == nullptr || name.empty() )
                return nullptr;
            const PropertyInfo* const pProperty     = pType->findProperty( name );
            const PropertyInfo&       pathProperty  = pType->requireCodeProperty( SW_PROPERTY_NAME( EngineDefaultAssets, _defaultMaterial ).get() );
            const bool                bPathProperty = pProperty != nullptr && pProperty->_typeName == pathProperty._typeName;
            return bPathProperty ? pProperty : nullptr;
        }

        /** @brief 표에 없는 종류 이름(코드의 오타 · 검증을 지나지 않은 데이터)을 오류로 남기고 멈춥니다. 조용히 Invalid 줄로 물러나면 그 패스가 아무것도 안 하는 채로 지나간다. */
        void reportUnknownType( NameHash nameHash )
        {
            FatalFormat::reportFatalError( "패스 종류 표에 없는 종류 이름을 찾았다(이름 해시 %#) - 코드가 적은 이름의 오타이거나 로드 검증을 지나지 않은 패스 서술이다", nameHash );
        }
    } // namespace

    const RenderPassTypeInfo* RenderPassTypeInfo::tryGet( RenderPassTypeKey type )
    {
        return RenderPassTypeTable::getLoaded( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>() ).tryGet( type );
    }

    const RenderPassTypeInfo& RenderPassTypeInfo::find( RenderPassTypeKey type )
    {
        const RenderPassTypeInfo* const pInfo = RenderPassTypeInfo::tryGet( type );
        if ( pInfo == nullptr )
            reportUnknownType( type._hash );
        return *pInfo;
    }

    const DataPath* RenderPassTypeInfo::findDefaultShader( const EngineDefaultAssets& engineDefaultAssets ) const
    {
        if ( _defaultShader.empty() )
            return nullptr;
        // 이름이 그 형식의 경로 칸인지는 표 검사가 로드 때 봤다(`RenderPassTypeTable::validate`).
        return EngineDefaultAssets::StaticType()->requireCodeProperty( _defaultShader ).getValuePointer<DataPath>( &engineDefaultAssets );
    }

    ComputeShaderParameterTable RenderPassTypeInfo::getComputeParameterTable() const
    {
        return ComputeShaderParameterTable{ _pComputeParameters, _computeParameterCount };
    }

    bool RenderPassTypeInfo::writesVelocityTo( const hashed_string& type, const RenderGraphPassDesc* pPassDesc )
    {
        if ( pPassDesc == nullptr || RenderPassTypeInfo::find( type ).writesVelocity() == false )
            return false;
        return ContainerUtil::containsIf( pPassDesc->_listResolvedColorOutput, []( const RenderGraphPassDesc::ResolvedAttachment& output )
        { return output._role == EngineTextureRole::Velocity; } );
    }

    RenderPassShaderSelection RenderPassTypeInfo::selectShader( const hashed_string& type, const RenderGraphPassDesc* pPassDesc, const EngineDefaultAssets& engineDefaultAssets )
    {
        const RenderPassTypeInfo& info = RenderPassTypeInfo::find( type );

        RenderPassShaderSelection selection;
        if ( pPassDesc != nullptr && pPassDesc->_shaderPath.empty() == false )
            selection._shaderPath = pPassDesc->_shaderPath.path();
        else if ( info.hasDefaultShader() )
            selection._shaderPath = info.findDefaultShader( engineDefaultAssets )->get();

        if ( pPassDesc != nullptr )
            selection._listDefine = pPassDesc->_listPermutation;
        if ( info.getPassDefine().empty() == false )
            VectorUtil::addUnique( selection._listDefine, info.getPassDefine() );
        // 씬 메시를 그리는 패스 PSO 는 머티리얼 없는 배치를 그린다 — 머티리얼 칸 0 을 적는다(에뮬은 칸 수가 없으면 머티리얼 칸 읽기가 정의되지 않는다).
        // 머티리얼 변형은 같은 이름을 머티리얼 칸 수로 바꾼다(MaterialPermutation::mergeDefine).
        if ( info.shouldDrawSceneMeshes() )
            selection._listDefine.push_back( MaterialPermutation::makeTextureCountDefine( 0 ) );
        // 화면 속도 — 출력 선언(데이터)이 정한다.
        // G버퍼는 명세가 속도 칸을 늘 가져 셰이더가 패스 define 만으로 쓴다(binding_output.hlsli 의 세 갈래 모두 `SW_PASS_GBUFFER` 가 먼저다).
        // 붙이면 그림은 같고 G버퍼로 그리는 머티리얼 변형마다 요청 · 바이너리 · PSO 가 한 벌 더 있다(표만으로 만든 G버퍼 PSO 의 변형과 글이 같다).
        if ( info.usesGBufferLayout() == false && RenderPassTypeInfo::writesVelocityTo( type, pPassDesc ) )
            selection._listDefine.push_back( kPassVelocityDefine );
        // 반응 마스크 — 속도와 같이 출력 선언이 정한다.
        const bool bReactive = pPassDesc != nullptr && ContainerUtil::containsIf( pPassDesc->_listResolvedColorOutput, []( const RenderGraphPassDesc::ResolvedAttachment& output )
        { return output._role == EngineTextureRole::Reactive; } );
        if ( bReactive )
            selection._listDefine.push_back( kPassReactiveDefine );
        // 셰이더 메시지 — 요구되면 모든 패스가 메시지 변형이다(Shipping 은 늘 없다). 메시지를 쓰지 않는 셰이더는 전처리한 글이 같아 산출물도 같다.
        if ( GPUMessageChannel::isRequested() )
            selection._listDefine.push_back( kGPUMessagesDefine );
        return selection;
    }

    RenderPassTypeInfo::ShaderStages RenderPassTypeInfo::enumerateShaderStages( const hashed_string& type, const RenderGraphPassDesc* pPassDesc, const vector<RenderPassAttachment>& listAttachment,
                                                                                const EngineDefaultAssets& engineDefaultAssets )
    {
        const RenderPassTypeInfo&       info   = RenderPassTypeInfo::find( type );
        const RenderPassShaderSelection shader = RenderPassTypeInfo::selectShader( type, pPassDesc, engineDefaultAssets );
        ShaderStages                    stages;
        if ( shader._shaderPath.empty() )
            return stages;
        const auto add = [&stages, &shader]( ShaderStage stage, string_view entryPoint )
        { stages._listStage.push_back( ShaderStages::Stage{ stage, shader._shaderPath, string( entryPoint ), shader._listDefine } ); };
        const auto resolvePassEntryPoint = [pPassDesc]( string RenderGraphPassDesc::* pEntryPoint, ShaderStage stage )
        { return ShaderStageInfo::resolveEntryPoint( pPassDesc != nullptr ? string_view( pPassDesc->*pEntryPoint ) : string_view{}, stage ); };

        if ( info.isComputePass() )
        {
            add( ShaderStage::Compute, resolvePassEntryPoint( &RenderGraphPassDesc::_computeEntryPoint, ShaderStage::Compute ) );
            return stages;
        }
        add( ShaderStage::Vertex, resolvePassEntryPoint( &RenderGraphPassDesc::_vertexEntryPoint, ShaderStage::Vertex ) );
        // 컬러 출력이 없는 패스(그림자 · 깊이 프리패스)는 픽셀 스테이지가 없다 — 그 위에 머티리얼 define 을 얹은 변형도 같은 판정을 물려받는다. 그림자 캐시 복원(WritesPixelDepth)만 컬러 없이 픽셀 깊이를 쓴다.
        const bool   bDeclaredColor = info.getColorFormats() == nullptr && pPassDesc != nullptr;
        const uint32 colorCount     = bDeclaredColor ? pPassDesc->collectColorOutputFormats( listAttachment, nullptr, kMaxColorAttachments, info.getColorTargetCount() ) : info.getColorTargetCount();
        if ( colorCount > 0 || info.writesPixelDepth() )
            add( ShaderStage::Pixel, resolvePassEntryPoint( &RenderGraphPassDesc::_pixelEntryPoint, ShaderStage::Pixel ) );
        if ( pPassDesc == nullptr )
            return stages;
        // 선택 스테이지는 진입점을 적은 패스만 쓴다.
        if ( pPassDesc->_geometryEntryPoint.empty() == false )
            add( ShaderStage::Geometry, pPassDesc->_geometryEntryPoint );
        if ( pPassDesc->_hullEntryPoint.empty() == false )
            add( ShaderStage::Hull, pPassDesc->_hullEntryPoint );
        if ( pPassDesc->_domainEntryPoint.empty() == false )
            add( ShaderStage::Domain, pPassDesc->_domainEntryPoint );
        if ( pPassDesc->_implementation == RenderPassExecutionMode::Compute && info.hasComputeImplementation() )
        {
            RenderPassShaderSelection computeShader = pPassDesc->selectComputeShader( engineDefaultAssets );
            stages._computeImplementation           = ShaderStages::Stage{ ShaderStage::Compute, std::move( computeShader._shaderPath ),
                                                                           string( ShaderStageInfo::find( ShaderStage::Compute )._pEntryPoint ), std::move( computeShader._listDefine ) };
        }
        return stages;
    }

    void RenderPassTypeInfo::appendWaveOperationDefine( const hashed_string& type, bool bWaveOperations, vector<string>& inoutListDefine )
    {
        if ( bWaveOperations || RenderPassTypeInfo::find( type ).usesWaveOperations() == false )
            return;
        const string define{ shaderslot::kNoWaveOperationsMacro };
        VectorUtil::addUnique( inoutListDefine, define );
    }

    bool RenderPassTypeInfo::mergeMaterialDefines( const vector<string>& listMaterialDefine, vector<string>& inoutListDefine ) const
    {
        const bool bMaterialShader = usesMaterialShader() || usesMaterialShaderForDepth( &listMaterialDefine );
        const bool bFadeDither     = needsFadeDitherPixelStage( &listMaterialDefine );
        bool       bMerged         = false;
        for ( const string& define : listMaterialDefine )
        {
            const bool bTaken = ( bMaterialShader && MaterialPermutation::isMaterialTag( define ) == false ) || ( bFadeDither && define == kAppearanceDitherDefine );
            if ( bTaken == false || VectorUtil::contains( inoutListDefine, define ) )
                continue;
            MaterialPermutation::mergeDefine( inoutListDefine, define );
            bMerged = true;
        }
        return bMerged;
    }

    bool RenderPassTypeInfo::isDiagnosticRequested( const hashed_string& type )
    {
        // 배포본은 정책 기본값(끔)이라 PSO 도 디스패치도 없다. 진단 패스가 아닌 줄의 스위치는 None 이라 늘 false 다.
        return RenderDiagnostics::get().isSwitchOn( RenderPassTypeInfo::find( type )._diagnosticRequest );
    }

    const RenderPassTypeTable& RenderPassTypeTable::getLoaded( const EngineDefaultAssetsSubsystem& startup )
    {
        return startup.getSettings<EngineDefaultSettings<RenderPassTypeTable, &EngineDefaultAssets::_passTypes>>();
    }

    const RenderPassTypeInfo* RenderPassTypeTable::tryGet( RenderPassTypeKey type ) const
    {
        size_t low  = 0;
        size_t high = _listNameHash.size();
        while ( low < high )
        {
            const size_t middle = low + ( high - low ) / 2;
            if ( _listNameHash[middle] < type._hash )
                low = middle + 1;
            else
                high = middle;
        }
        const bool bFound = low < _listNameHash.size() && _listNameHash[low] == type._hash;
        return bFound ? &_listType[_listNameRow[low]] : nullptr;
    }

    void RenderPassTypeTable::validate( ValidationContext& context ) const
    {
        using Flag           = RenderPassTraitFlag;
        using Execution      = RenderPassExecution;
        using Scope          = RenderPassScope;
        const auto addBroken = [&context]( const RenderPassTypeInfo& row, string_view rule )
        { context.addError( "RenderPassTypeTable.RuleBroken", "패스 종류 '%#': %#", row._name, rule ); };
        const auto hasTypeNamed = [this]( NameHash nameHash )
        {
            return ContainerUtil::containsIf( _listType, [nameHash]( const RenderPassTypeInfo& other )
            { return other._name.empty() == false && other._name.getHash() == nameHash; } );
        };

        // 빈 이름의 열쇠(종류를 적지 않은 패스)가 가리킬 줄이 있어야 한다 — 없으면 `RenderPassTypeInfo::find` 가 빈 종류에서 멈춘다.
        if ( hasTypeNamed( hashed_string::computeHash( RenderPassTypeKey::kInvalidName ) ) == false )
            context.addError( "RenderPassTypeTable.InvalidTypeMissing", "패스 종류 표에 '%#' 줄이 없다 - 종류를 적지 않은 패스가 읽을 줄이다", RenderPassTypeKey::kInvalidName );

        for ( size_t index = 0; index < _listType.size(); ++index )
        {
            const RenderPassTypeInfo& row = _listType[index];
            if ( row._name.empty() )
            {
                context.addError( "RenderPassTypeTable.TypeNameMissing", "패스 종류 표의 %# 째 줄에 이름(_name)이 없다", static_cast<uint32>( index ) );
                continue;
            }
            // 이름이 종류의 정체다 — 겹친 이름(대소문자만 다른 것 · 해시가 겹친 것 포함)은 뒤 줄을 조회에서 가린다.
            for ( size_t earlierIndex = 0; earlierIndex < index; ++earlierIndex )
            {
                const RenderPassTypeInfo& earlier = _listType[earlierIndex];
                if ( earlier._name.empty() == false && earlier._name.getHash() == row._name.getHash() )
                {
                    context.addError( "RenderPassTypeTable.TypeNameDuplicated", "패스 종류 '%#' 을 두 번 적었다(%# 째 · %# 째 줄, 대소문자는 가리지 않는다)", row._name, static_cast<uint32>( earlierIndex ),
                                      static_cast<uint32>( index ) );
                }
                if ( row._depthPrimedSlot.empty() == false && earlier._depthPrimedSlot.getHash() == row._depthPrimedSlot.getHash() )
                    addBroken( row, "_depthPrimedSlot 의 이름을 앞 줄도 적었다(슬롯의 줄 이름은 겹치지 않는다)" );
            }
            // 범위는 줄마다 적는다 — 줄 차례로 짐작하지 않으므로 줄을 어디에 끼워도 분류가 바뀌지 않는다. 여러 번 둘 수 있는 종류는 RepeatableView 다.
            if ( row._scope == Scope::Unset )
                context.addError( "RenderPassTypeTable.ColumnMissing", "패스 종류 '%#': 필수 칸 _scope 를 적지 않았다", row._name );

            // 줄이 이름으로 가리키는 것은 등록돼 있어야 한다(없는 이름을 기본값으로 대신하지 않는다).
            if ( row._defaultShader.empty() == false && findDefaultAssetPathProperty( row._defaultShader ) == nullptr )
                context.addError( "RenderPassTypeTable.NameUnknown", "패스 종류 '%#': _defaultShader '%#' 은 엔진 기본 에셋(EngineDefaultAssets)의 경로 칸 이름이 아니다", row._name, row._defaultShader );
            if ( row._computeShader.empty() == false && NamedEntryRegistry<ComputeShaderRegistration>::find( string_view( row._computeShader ) ) == nullptr )
            {
                context.addError( "RenderPassTypeTable.NameUnknown", "패스 종류 '%#': _computeShader '%#' 은 등록된 컴퓨트 셰이더 형식이 아니다 - 등록된 이름: %#", row._name, row._computeShader,
                                  NamedEntryRegistry<ComputeShaderRegistration>::joinNames() );
            }
            // 깊이 프리패스 뒤의 슬롯은 이 줄에서 만든다(`postLoad`). 대신 그릴 패스가 하나로 정해지고(View) 씬 메시의 깊이를 쓰는 줄이며, 슬롯의 PSO 는 표의 셰이더가 있어야 선다.
            if ( row._depthPrimedSlot.empty() == false )
            {
                const bool bSinglePass  = row._scope == Scope::View && row.needsPassDesc() == false && row.hasDefaultShader();
                const bool bDepthMeshes = row.hasFlag( Flag::DrawsSceneMeshes ) && row.hasFlag( Flag::DepthWrite );
                if ( bSinglePass == false || bDepthMeshes == false )
                    addBroken( row, "_depthPrimedSlot 은 View 범위 · DrawsSceneMeshes · DepthWrite · _defaultShader 줄만 적는다(RequiresPassDesc 줄은 적지 않는다)" );
                if ( hasTypeNamed( row._depthPrimedSlot.getHash() ) )
                    context.addError( "RenderPassTypeTable.TypeNameDuplicated", "패스 종류 '%#': _depthPrimedSlot '%#' 은 이미 있는 줄의 이름이다", row._name, row._depthPrimedSlot );
            }

            // 매개변수 표는 엔진 컴퓨트의 것이다 — 다른 실행에 적으면 아무도 읽지 않는다.
            if ( row._computeShader.empty() == false && row._execution != Execution::EngineCompute )
                addBroken( row, "_computeShader 는 _execution 이 EngineCompute 인 줄만 적는다" );
            // 깊이만 쓰는 패스는 컬러 RT 가 없다. 고정 포맷은 한 곳에서만 온다(목록이나 G버퍼 명세)이고 RT 수는 그 길이다.
            const bool bFixedFormats = row._listColorFormat.empty() == false;
            const bool bNamesFormats = bFixedFormats || row.hasFlag( Flag::ColorFormatsFromGBufferLayout );
            const bool bHasColor     = row._colorTargetCount != 0 || bNamesFormats;
            if ( row.hasFlag( Flag::DepthOnly ) && bHasColor )
                addBroken( row, "DepthOnly 줄은 _colorTargetCount 가 0 이고 고정 컬러 포맷이 없어야 한다" );
            if ( bFixedFormats && row.hasFlag( Flag::ColorFormatsFromGBufferLayout ) )
                addBroken( row, "_listColorFormat 과 ColorFormatsFromGBufferLayout 를 함께 적을 수 없다" );
            if ( bFixedFormats && row._listColorFormat.size() > kMaxColorAttachments )
                addBroken( row, "_listColorFormat 이 컬러 첨부 상한(kMaxColorAttachments)보다 길다" );
            const bool bCountDisagrees = bFixedFormats && row._colorTargetCount != 1 && row._colorTargetCount != row._listColorFormat.size();
            if ( bCountDisagrees )
                addBroken( row, "_colorTargetCount 가 _listColorFormat 의 길이와 다르다(고정 포맷을 적으면 수는 적지 않는다)" );
            // 머티리얼 셰이더 · 뷰 모드 · 반투명 배치는 씬 메시를 그리는 패스의 성질이다.
            const Flag kMeshOnlyFlags = Flag::UsesMaterialShader | Flag::AppliesViewMode | Flag::DrawsTransparentBatch | Flag::DepthOnly | Flag::CullFront | Flag::MaterialFixedState | Flag::MaterialBlend |
                                        Flag::WritesVelocity;
            if ( row.hasFlag( kMeshOnlyFlags ) && row.hasFlag( Flag::DrawsSceneMeshes ) == false )
                addBroken( row, "머티리얼 셰이더 · 뷰 모드 · 반투명 배치 · 깊이 전용 · 앞면 컬링 · 머티리얼 상태 · 화면 속도 깃발은 DrawsSceneMeshes 줄만 적는다" );
            // 파이프라인 XML 밖의 씬 메시 PSO 는 대신 그리는 슬롯뿐이고 그 줄은 `_depthPrimedSlot` 이 만든다 — 쿠커는 표의 줄과 머티리얼을 곱하지 않는다.
            if ( row.hasFlag( Flag::DrawsSceneMeshes ) && row.isViewPass() == false )
                addBroken( row, "DrawsSceneMeshes 는 뷰 패스만 적는다" );
            // 머티리얼로 배치를 거르는 것도 씬 메시 패스의 성질이다.
            const bool bFiltersByMaterial = row._requiredMaterialDefine.empty() == false || row._excludedMaterialDefine.empty() == false;
            if ( bFiltersByMaterial && row.hasFlag( Flag::DrawsSceneMeshes ) == false )
                addBroken( row, "_requiredMaterialDefine · _excludedMaterialDefine 은 DrawsSceneMeshes 줄만 적는다" );
            // 입력 계약은 깃발과 함께 적는다. 계약의 역할은 첨부가 맡을 수 있는 칸이고 고정 배열(RenderPassInputSignature::kMaxRole)에 든다.
            const bool bListsInputs = row._listRequiredInput.empty() == false || row._listOptionalInput.empty() == false;
            if ( bListsInputs && row.hasFlag( Flag::HasInputContract ) == false )
                addBroken( row, "_listRequiredInput · _listOptionalInput 은 HasInputContract 와 함께 적는다" );
            if ( row._listRequiredInput.size() > RenderPassInputSignature::kMaxRole || row._listOptionalInput.size() > RenderPassInputSignature::kMaxRole )
                addBroken( row, "입력 계약의 필수 · 선택 역할이 상한(RenderPassInputSignature::kMaxRole)보다 많다" );
            for ( const vector<EngineTextureRole>* pListRole : { &row._listRequiredInput, &row._listOptionalInput } )
            {
                for ( const EngineTextureRole role : *pListRole )
                {
                    if ( RenderPassInputSignature::isAttachmentRole( role ) == false )
                        context.addError( "RenderPassTypeTable.RuleBroken", "패스 종류 '%#': 입력 계약의 역할 '%#' 은 첨부가 맡을 수 없는 칸이다", row._name, RenderPassInputSignature::getEngineTextureRoleName( role ) );
                }
            }
            // 일반 풀스크린 실행은 선언한 입력을 계약대로 건다.
            if ( row.hasFlag( Flag::GenericFullscreen ) && row.hasFlag( Flag::HasInputContract ) == false )
                addBroken( row, "GenericFullscreen 줄은 HasInputContract 가 있어야 한다" );
            // 꺼진 패스는 실행 계획에서 빠진다(`FrameGraphExecutor::selectGraphPlan` — 실행 콜백이 단언한다). 실행 종류가 출력 이름의 연결을 볼 필요가 없어 종류로 가르는 조건을 두지 않는다.
            // 건너뛸 수 있는 효과(`shouldSkipWithoutPostProcess`)는 빠지는 방법(원본을 가리킴 · 출력 없음)이 정확히 하나다.
            if ( row.hasFlag( Flag::BypassesToSource ) && row.hasFlag( Flag::OmittedWhenOff ) )
                addBroken( row, "BypassesToSource 와 OmittedWhenOff 를 함께 적을 수 없다" );
            // 표의 컴퓨트 패스는 뷰 패스가 아니고(프레임 패스 · 내부 슬롯) 그래픽스 성질을 갖지 않는다. XML 이 셰이더를 고르는 컴퓨트는 뷰 패스이고 표의 셰이더가 없다.
            const bool bGraphicsTraits        = row.hasFlag( Flag::DrawsSceneMeshes | Flag::GenericFullscreen );
            const bool bEngineCompute         = row._execution == Execution::EngineCompute;
            const bool bEngineComputeShape    = row.isViewPass() == false && row.hasDefaultShader();
            const bool bPipelineCompute       = row._execution == Execution::PipelineCompute;
            const bool bPipelineComputeShape  = row.isViewPass() && row.hasDefaultShader() == false;
            const bool bEngineComputeBroken   = bGraphicsTraits || bEngineComputeShape == false;
            const bool bPipelineComputeBroken = bGraphicsTraits || bPipelineComputeShape == false;
            if ( bEngineCompute && bEngineComputeBroken )
                addBroken( row, "EngineCompute 줄은 뷰 패스가 아니고 그래픽스 깃발이 없고 _defaultShader 가 있어야 한다" );
            if ( bPipelineCompute && bPipelineComputeBroken )
                addBroken( row, "PipelineCompute 줄은 뷰 패스이고 그래픽스 깃발과 _defaultShader 가 없어야 한다" );
            // 프레임 패스는 표의 셰이더로 돈다(XML 이 셰이더 칸을 비운다 — 검증). 기본 셰이더가 없으면 PSO 도 실행도 없다.
            if ( row._scope == Scope::Frame && row.hasDefaultShader() == false )
                addBroken( row, "Frame 범위의 줄은 _defaultShader 가 있어야 한다" );
            // 웨이브 없는 변형은 엔진 컴퓨트 PSO 만 고른다(`FramePSOManager::createPassPSOs` · 쿠커의 표 단계) — 다른 실행에 붙이면 아무도 변형을 만들지 않는다.
            if ( row.hasFlag( Flag::RequiresGPUCulling | Flag::UsesWaveOperations ) && bEngineCompute == false )
                addBroken( row, "RequiresGPUCulling · UsesWaveOperations 는 EngineCompute 줄만 적는다" );
            // 화면 속도는 깊이와 같은 픽셀의 값이다 — 깊이를 쓰는 불투명 패스와, 덮임이 문턱을 넘는 픽셀만 덮어쓰는 반투명 패스가 쓴다.
            const bool bVelocityOwner = row.hasFlag( Flag::DepthWrite ) || row.hasFlag( Flag::DrawsTransparentBatch );
            if ( row.hasFlag( Flag::WritesVelocity ) && bVelocityOwner == false )
                addBroken( row, "WritesVelocity 는 깊이를 쓰는 불투명 줄과 반투명 줄만 적는다" );
            // 컴퓨트 구현은 일반 풀스크린 패스의 다른 실행이다 — 같은 입력 계약 · 같은 셰이더 파일을 쓴다.
            const bool bGraphicsOrCompute  = row._execution == Execution::GraphicsOrCompute;
            const bool bFullscreenByShader = row.hasFlag( Flag::GenericFullscreen ) && row.hasDefaultShader();
            if ( bGraphicsOrCompute && bFullscreenByShader == false )
                addBroken( row, "GraphicsOrCompute 줄은 GenericFullscreen 이고 _defaultShader 가 있어야 한다" );
            // 컴퓨트 구현은 효과 값을 루트 상수로 받는다(PassCB 가 없다) — 어느 엔진 상수를 옮길지는 줄이 적는다. 적지 않으면 셰이더가 0 을 읽고, 다른 실행에 적으면 아무도 읽지 않는다.
            if ( bGraphicsOrCompute != row._computeImplementationConstant.has_value() )
                addBroken( row, "_computeImplementationConstant 는 GraphicsOrCompute 줄만, 꼭 적는다" );
            // 남은 출력을 다시 읽는 판정과 뷰에서 켜지는 조건은 뷰 패스 고르기 하나가 본다 — 다른 범위의 패스에 적으면 아무도 보지 않는다.
            if ( row._cacheInputs != RenderPassCacheInputs::None && row.isViewPass() == false )
                addBroken( row, "_cacheInputs 는 뷰 패스만 적는다" );
            if ( row._viewCondition != RenderPassViewCondition::Always && row.isViewPass() == false )
                addBroken( row, "_viewCondition 은 뷰 패스만 적는다" );
            // 실행 원형은 파이프라인 패스만 고른다. 이름을 적지 않은 파이프라인 패스는 일반 풀스크린 깃발이 원형을 고른다 — 둘 다 없으면 실행할 함수가 없다.
            // 깃발이 있는 줄이 이름도 적으면 이름의 원형으로 돈다(볼륨 구름 · 볼륨 안개 주입 · 톤맵 · 조명 · 먼 구름 맵 — 풀스크린 한 장에 제 단계를 더한다).
            const bool bNamesExecutor = row._executor.empty() == false;
            const bool bHasExecutor   = bNamesExecutor || row.hasFlag( Flag::GenericFullscreen );
            if ( bNamesExecutor && row.isPipelinePass() == false )
                addBroken( row, "_executor 는 파이프라인 패스(View · RepeatableView · Frame)만 적는다" );
            if ( row.isPipelinePass() && bHasExecutor == false )
                addBroken( row, "파이프라인 패스는 _executor 나 GenericFullscreen 이 있어야 한다" );
            // 규칙은 뷰 그래프의 검증(`RenderPipelineAsset::validate`)만 읽는다 — 다른 범위의 줄에 적으면 아무도 보지 않는다.
            if ( row._listRule.empty() == false && row.isViewPass() == false )
                addBroken( row, "_listRule 은 뷰 패스만 적는다" );
            // 이름으로 읽는 풀스크린 패스는 역할 계약이 없다 — 둘을 함께 적으면 계약이 선언한 입력을 역할로 검사한다.
            if ( row.hasFlag( Flag::BindsInputsByName ) && row.hasFlag( Flag::HasInputContract ) )
                addBroken( row, "BindsInputsByName 과 HasInputContract 를 함께 적을 수 없다" );
            // 가닥 머리카락은 씬 메시 패스의 타깃에 함께 그린다.
            if ( row.hasFlag( Flag::DrawsStrandHair ) && row.hasFlag( Flag::DrawsSceneMeshes ) == false )
                addBroken( row, "DrawsStrandHair 는 DrawsSceneMeshes 줄만 적는다" );
        }
    }

    bool RenderPassTypeTable::postLoad( string_view /*sourceLabel*/ )
    {
        // 대신 그리는 슬롯은 파일에 줄이 없다 — 받는 줄(`_depthPrimedSlot`)을 통째로 옮긴 내부 줄이고 깊이만 쓰지 않는다. 칸을 따로 적으면 받는 줄과 어긋난다.
        const size_t declaredCount = _listType.size();
        for ( size_t index = 0; index < declaredCount; ++index )
        {
            if ( _listType[index]._depthPrimedSlot.empty() )
                continue;
            RenderPassTypeInfo slot = _listType[index];
            slot._targetSourceType  = slot._name;
            slot._name              = slot._depthPrimedSlot;
            slot._depthPrimedSlot   = hashed_string{};
            slot._scope             = RenderPassScope::Internal;
            slot._executor          = hashed_string{};
            slot._flags             = EnumUtil::clearFlag( slot._flags, RenderPassTraitFlag::DepthWrite );
            _listType.push_back( std::move( slot ) );
        }

        const size_t typeCount = _listType.size();
        _listNameHash.clear();
        _listNameRow.clear();
        _listNameHash.reserve( typeCount );
        _listNameRow.reserve( typeCount );
        for ( size_t index = 0; index < typeCount; ++index )
        {
            RenderPassTypeInfo& row = _listType[index];
            row._index              = static_cast<uint32>( index );

            // 이름 색인(해시 오름차순) — 줄 전체를 훑지 않고 해시 목록만 이분 탐색한다. 겹친 이름은 표 검사가 이미 거절했다.
            _listNameHash.push_back( row._name.getHash() );
            _listNameRow.push_back( row._index );
            for ( size_t slot = _listNameHash.size() - 1; slot > 0 && _listNameHash[slot - 1] > _listNameHash[slot]; --slot )
            {
                std::swap( _listNameHash[slot - 1], _listNameHash[slot] );
                std::swap( _listNameRow[slot - 1], _listNameRow[slot] );
            }

            row._inputContract = RenderPassInputSignature{};
            for ( const EngineTextureRole role : row._listRequiredInput )
            {
                row._inputContract._arrRequired[row._inputContract._requiredCount++] = role;
            }
            for ( const EngineTextureRole role : row._listOptionalInput )
            {
                row._inputContract._arrOptional[row._inputContract._optionalCount++] = role;
            }
            row._engineResourceMask = 0;
            for ( const RenderPassEngineResource resource : row._listEngineResource )
            {
                row._engineResourceMask |= EnumUtil::bit<uint32>( resource );
            }
            row._highlightStyleMask = 0;
            for ( const InstanceHighlightStyle style : row._listHighlightStyle )
            {
                row._highlightStyleMask = static_cast<uint8>( row._highlightStyleMask | EnumUtil::bit<uint32>( style ) );
            }
            row._ruleMask = 0;
            for ( const RenderPassRule rule : row._listRule )
            {
                row._ruleMask |= EnumUtil::bit<uint32>( rule );
            }
            row._defaultMaterialFilter = MaterialPassFilter{ row._requiredMaterialDefine, row._excludedMaterialDefine };

            const ComputeShaderRegistration* const pComputeShader = row._computeShader.empty() ? nullptr : NamedEntryRegistry<ComputeShaderRegistration>::find( string_view( row._computeShader ) );
            row._pComputeParameters                               = pComputeShader != nullptr ? pComputeShader->_parameters._pParameter : nullptr;
            row._computeParameterCount                            = pComputeShader != nullptr ? pComputeShader->_parameters._count : 0;

            // G버퍼 MRT 의 고정 포맷은 명세에서 슬롯 차례로 뽑는다 — 첨부 수가 바뀌어도 고칠 목록이 없다.
            if ( row.hasFlag( RenderPassTraitFlag::ColorFormatsFromGBufferLayout ) )
            {
                row._listColorFormat.clear();
                for ( const GBufferLayout::AttachmentDesc& attachment : GBufferLayout::kArrAttachment )
                {
                    row._listColorFormat.push_back( attachment._format );
                }
            }
            // 고정 포맷이 있으면 컬러 RT 수는 그 길이다(포맷과 수를 따로 적지 않는다).
            if ( row._listColorFormat.empty() == false )
                row._colorTargetCount = static_cast<uint32>( row._listColorFormat.size() );
        }
        return true;
    }
} // namespace sw
