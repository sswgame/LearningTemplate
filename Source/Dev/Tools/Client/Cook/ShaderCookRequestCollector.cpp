/**
 * @file ShaderCookRequestCollector.cpp
 * @brief 무엇을 쿠킹할지 정합니다. 파이프라인 XML · 머티리얼 · 글 에셋의 셰이더 참조를 훑어 (셰이더 · 진입점 · define) 목록을 만듭니다.
 * @details 쿠킹하는 일(`Shader/Compile/ShaderCooker.cpp`)과 나누는 이유는 입력이 다르기 때문입니다. 여기 입력은 에셋(파이프라인 · 머티리얼)이고
 *          저쪽 입력은 요청 하나입니다. 런타임이 만드는 퍼뮤테이션과 여기서 만드는 요청이 어긋나면 Shipping 에서
 *          매니페스트 미스로 떨어지므로, define 을 합치는 규칙(`mergeDefines`)과 패스 기본 셰이더를 고르는 규칙이
 *          런타임과 같은 자리를 봐야 합니다. 그 대조가 이 파일의 일입니다.
 */
#include "pch.h"

#include "Dev/Tools/Client/Cook/ShaderCookRequestCollector.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathText.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Asset/Reference/AssetReferenceFields.h"
#include "Dev/Tools/Cook/ShippedRenderLayer.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Config/MaterialQualityLevel.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Graphics/Material/Material.h"
#include "Engine/Graphics/Material/MaterialPermutation.h"
#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Graphics/View/RenderViewMode.h"
#include "Engine/GraphicsCore/ShaderSourceAsset.h"
#include "Engine/Renderer/Pipeline/RenderPassKindInfo.h"
#include "Engine/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/Serialization/Reference/AssetRefBase.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 모으는 중인 요청 목록과 그 색인입니다 — 같은 요청(셰이더 · 진입점 · 스테이지 · 퍼뮤테이션)과 같은 출처 묶음을 해시로 찾는다.
         * @details 예전에는 더할 때마다 목록 전체를 훑어(요청 수의 제곱) 엔진 도메인만 모아도 Debug 12 초가 걸렸고, 부하 아래에서 단위 테스트 시한(30 초)을 넘었다.
         */
        struct RequestList
        {
            vector<ShaderCookRequest>&              _list;
            unordered_map<string, uint32>           _mapIndex;         ///< 요청 열쇠(`makeRequestKey` — 정렬한 퍼뮤테이션 해시) → `_list` 번호
            unordered_map<string, uint32>           _mapRawIndex;      ///< 정렬 전 원문 열쇠(`makeRawKey`) → `_list` 번호 — 메시 패스 × 머티리얼 조합은 대부분 같은 원문의 중복이라 해시(복사 · 정렬)를 건너뛴다
            unordered_map<string, uint32>           _mapOriginGroupID; ///< 출처 묶음 열쇠(`makeOriginKey`) → 묶음 번호. 긴 열쇠 글은 묶음을 만들 때 한 번만 해시한다
            unordered_set<uint64>                   _setRequestOrigin; ///< 이미 단 (요청 번호 << 32 | 묶음 번호). 같은 묶음이 보기 모드 × 스테이지만큼 다시 와서 글 열쇠로 견주면 수집 시간의 1/5 이 든다
            vector<ShaderCookRequest::OriginAssets> _listOriginGroup;  ///< 묶음 번호 → 묶음. 요청은 이것을 나눠 든다(복사하지 않는다)
        };

        /** @brief 출처 묶음의 번호(`RequestList::_mapOriginGroupID`)입니다. 번호는 묶음마다 한 번만 정한다. */
        struct OriginGroup
        {
            uint32 _id;
        };

        /** @brief 요청을 쓰는 PSO 의 모양입니다(`ShaderCookRequest::_pipelineStages` · `_bMaterialTessellation` 으로 간다 — 쿠커가 형식마다 굽을지 정한다). 기본값은 모든 형식에 굽는다. */
        struct PipelineUse
        {
            ShaderStageFlag _stages{ ShaderStageFlag::None };
            bool            _bMaterialTessellation{ false };
        };

        struct ShaderCookRequestCollectorInternal
        {
            static string makeRequestKey( const string& normPath, string_view entryPoint, ShaderStage stage, uint64 permutationHash )
            {
                StringBuilder<constant::buffer::kMax256> builder;
                builder.appendFormat( "%#\n%#\n%#\n%#", normPath, entryPoint, static_cast<uint64>( stage ), permutationHash );
                return string( builder.view() );
            }

            static string makeRawKey( string_view shaderPath, string_view entryPoint, ShaderStage stage, const vector<string>& listPermutation )
            {
                StringBuilder<constant::buffer::kMax512> builder;
                builder.appendFormat( "%#\n%#\n%#", shaderPath, entryPoint, static_cast<uint64>( stage ) );
                for ( const string& define : listPermutation )
                {
                    builder.appendFormat( "\n%#", define );
                }
                return string( builder.view() );
            }

            static uint32 findOrAddOriginGroupID( RequestList& inoutListRequest, const vector<string>& listAsset )
            {
                const uint32 nextID        = static_cast<uint32>( inoutListRequest._listOriginGroup.size() );
                const auto [it, bInserted] = inoutListRequest._mapOriginGroupID.emplace( makeOriginKey( listAsset ), nextID );
                if ( bInserted )
                    inoutListRequest._listOriginGroup.push_back( sw::make_shared<const vector<string>>( listAsset ) );
                return it->second;
            }

            static OriginGroup makeOriginGroup( RequestList& inoutListRequest, const vector<string>& listAsset ) { return OriginGroup{ findOrAddOriginGroupID( inoutListRequest, listAsset ) }; }

            static uint64 makeRequestOriginKey( uint32 index, uint32 groupID ) { return ( static_cast<uint64>( index ) << 32 ) | groupID; }

            static void addOrigin( RequestList& outListRequest, uint32 index, const OriginGroup& group )
            {
                // 같은 바이너리를 다른 출처도 요청한다 — 어느 한 출처가 닿으면 필요하다(`ShaderCookRequest::_listOrigin`).
                if ( outListRequest._setRequestOrigin.insert( makeRequestOriginKey( index, group._id ) ).second )
                    outListRequest._list[index]._listOrigin.push_back( outListRequest._listOriginGroup[group._id] );
            }

            static string makeOriginKey( const vector<string>& listOrigin )
            {
                StringBuilder<constant::buffer::kMax512> builder;
                for ( const string& origin : listOrigin )
                {
                    builder.appendFormat( "%#\n", origin );
                }
                return string( builder.view() );
            }

            /** @brief 같은 바이너리를 쓰는 PSO 가 여럿이면 어느 하나라도 만들 수 있는 형식에 굽는다. 스테이지는 교집합이고, 변위는 모두 변위일 때만 참이다. */
            static void mergePipelineUse( ShaderCookRequest& inoutRequest, const PipelineUse& use )
            {
                inoutRequest._pipelineStages &= use._stages;
                if ( use._bMaterialTessellation == false )
                    inoutRequest._bMaterialTessellation = SW_FALSE;
            }

            /** @brief @p readableRoleMask 는 요청을 낸 패스 종류가 읽어도 되는 역할이다(`RenderPassKindInfo::getReadableRoleMask` — 패스가 아닌 요청은 모두 켠 값). */
            static void appendRequestUnique( RequestList& outListRequest, string_view shaderPath, string_view entryPoint, ShaderStage stage, const vector<string>& listPermutation,
                                             const vector<string>& listOrigin, uint64 readableRoleMask = RenderPassKindInfo::kAnyRoleMask, const PipelineUse& use = {} )
            {
                appendRequestUniqueGroups( outListRequest, shaderPath, entryPoint, stage, listPermutation, vector<OriginGroup>{ makeOriginGroup( outListRequest, listOrigin ) }, readableRoleMask, use );
            }

            /** @brief 요청 하나를 더합니다(이미 있으면 출처 묶음만) — @p listOriginGroup 은 이 요청을 낸 출처 묶음들이다(같은 패스를 가진 파이프라인 여럿). */
            static void appendRequestUniqueGroups( RequestList& outListRequest, string_view shaderPath, string_view entryPoint, ShaderStage stage, const vector<string>& listPermutation,
                                                   const vector<OriginGroup>& listOriginGroup, uint64 readableRoleMask = RenderPassKindInfo::kAnyRoleMask, const PipelineUse& use = {} )
            {
                if ( shaderPath.empty() || entryPoint.empty() )
                    return;

                string     rawKey = makeRawKey( shaderPath, entryPoint, stage, listPermutation );
                const auto rawIt  = outListRequest._mapRawIndex.find( rawKey );
                if ( rawIt != outListRequest._mapRawIndex.end() )
                {
                    outListRequest._list[rawIt->second]._readableRoleMask &= readableRoleMask; // 같은 바이너리를 쓰는 패스 종류 모두의 계약을 지킨다
                    mergePipelineUse( outListRequest._list[rawIt->second], use );
                    for ( const OriginGroup& group : listOriginGroup )
                    {
                        addOrigin( outListRequest, rawIt->second, group );
                    }
                    return;
                }
                const uint64 permutationHash = ShaderCooker::computePermutationHash( listPermutation );
                const string normPath        = PathText::normalizeSeparators( shaderPath );
                const string requestKey      = makeRequestKey( normPath, entryPoint, stage, permutationHash );
                const auto   indexIt         = outListRequest._mapIndex.find( requestKey );
                if ( indexIt != outListRequest._mapIndex.end() )
                {
                    outListRequest._mapRawIndex.emplace( std::move( rawKey ), indexIt->second ); // 같은 define 집합의 다른 순서 · 표기
                    outListRequest._list[indexIt->second]._readableRoleMask &= readableRoleMask;
                    mergePipelineUse( outListRequest._list[indexIt->second], use );
                    for ( const OriginGroup& group : listOriginGroup )
                    {
                        addOrigin( outListRequest, indexIt->second, group );
                    }
                    return;
                }

                ShaderCookRequest request;
                request._shaderPath            = normPath;
                request._entryPoint            = string( entryPoint );
                request._stage                 = stage;
                request._listPermutation       = listPermutation;
                request._permutationHash       = permutationHash;
                request._readableRoleMask      = readableRoleMask;
                request._pipelineStages        = use._stages;
                request._bMaterialTessellation = use._bMaterialTessellation ? SW_TRUE : SW_FALSE;
                const uint32 index             = static_cast<uint32>( outListRequest._list.size() );
                outListRequest._mapIndex.emplace( requestKey, index );
                outListRequest._mapRawIndex.emplace( std::move( rawKey ), index );
                outListRequest._list.push_back( std::move( request ) );
                for ( const OriginGroup& group : listOriginGroup )
                {
                    addOrigin( outListRequest, index, group );
                }
            }

            /** @brief 씬 메시를 그리는 패스 하나입니다. 머티리얼과 곱해 변형을 만들 대상입니다. */
            struct MeshPassInfo
            {
                string             _shaderPath;
                string             _vertexEntryPoint;
                string             _pixelEntryPoint;
                vector<string>     _listPermutation;
                RenderPassKind     _passType{ RenderPassKind::Invalid };
                MaterialPassFilter _materialFilter; ///< 이 패스가 그리는 머티리얼(런타임과 같은 값 — 파이프라인 패스는 서술의 거르기, 표 · 내부 슬롯은 표의 기본값)
                vector<string>     _listOrigin;     ///< 이 패스를 낸 파이프라인(`ShaderCookRequest::_listOrigin` 의 한 묶음 — 표의 패스는 비었다)
                bool               _bUsesMaterialShader{ false };
                bool               _bAppliesViewMode{ false };
                bool               _bHasPixelStage{ false };
            };

            /** @brief 메시 패스 하나가 그리는 변형 하나입니다 — 셰이더 경로, define, 픽셀 스테이지 유무(깊이 패스의 알파 컷오프는 패스와 달리 PS 가 있다), 헐 · 도메인 유무(변위 머티리얼). */
            struct MeshDrawVariant
            {
                string              _shaderPath;
                vector<string>      _listDefine;
                bool                _bHasPixelStage{ false };
                bool                _bTessellates{ false };
                vector<OriginGroup> _listOriginGroup; ///< 이 변형을 내는 출처 묶음들(패스 출처마다 + 머티리얼 출처 — `ShaderCookRequest::_listOrigin`)
            };

            /** @brief 메시 패스 하나가 이 변형으로 그릴 때의 VS(그리고 픽셀 스테이지가 있으면 PS, 변위 머티리얼이면 HS · DS) 요청을 더합니다. */
            static void appendMeshPassRequest( RequestList& outListRequest, const MeshPassInfo& passInfo, const MeshDrawVariant& drawVariant,
                                               const vector<string>& listDefine )
            {
                // 변위 변형의 PSO 는 VS · PS 까지 테셀레이션 없는 백엔드에서 만들지 않는다(변위 VS 는 SV_Position 없이 제어점을 헐에 넘긴다).
                PipelineUse use;
                use._stages = ShaderStageFlag::Vertex | ( drawVariant._bHasPixelStage ? ShaderStageFlag::Pixel : ShaderStageFlag::None ) |
                              ( drawVariant._bTessellates ? ShaderStageFlag::Hull | ShaderStageFlag::Domain : ShaderStageFlag::None );
                use._bMaterialTessellation = drawVariant._bTessellates;
                const uint64 anyRole       = RenderPassKindInfo::kAnyRoleMask;
                appendRequestUniqueGroups( outListRequest, drawVariant._shaderPath, passInfo._vertexEntryPoint, ShaderStage::Vertex, listDefine, drawVariant._listOriginGroup, anyRole, use );
                if ( drawVariant._bHasPixelStage )
                    appendRequestUniqueGroups( outListRequest, drawVariant._shaderPath, passInfo._pixelEntryPoint, ShaderStage::Pixel, listDefine, drawVariant._listOriginGroup, anyRole, use );
                // 진입점은 런타임 변형(`MaterialPSOVariantManager::createMaterialPSOVariant`)과 같은 스테이지 기본값이다.
                if ( drawVariant._bTessellates )
                {
                    appendRequestUniqueGroups( outListRequest, drawVariant._shaderPath, ShaderStageInfo::find( ShaderStage::Hull )._pEntryPoint, ShaderStage::Hull, listDefine, drawVariant._listOriginGroup,
                                               anyRole, use );
                    appendRequestUniqueGroups( outListRequest, drawVariant._shaderPath, ShaderStageInfo::find( ShaderStage::Domain )._pEntryPoint, ShaderStage::Domain, listDefine,
                                               drawVariant._listOriginGroup, anyRole, use );
                }
            }

            /** @brief 머티리얼 하나가 요구하는 셰이더 경로와 런타임과 같은 define 목록입니다. */
            struct MaterialVariantInfo
            {
                string         _shaderPath;
                vector<string> _listDefine;
                vector<string> _listOrigin; ///< 머티리얼 에셋 id 하나(`ShaderCookRequest::_listOrigin` 의 한 묶음)
            };

            /**
             * @brief 훑은 파일 @p absPath 의 에셋 id(팩 고르기의 id 와 같은 규칙의 정규화 경로)입니다. 훑는 루트가 도메인 하나여도 같다. 출처 칸에 든다.
             * @details 파생 뿌리의 산출물은 `imported/…` 다(`AssetPaths::toContentAssetID`). 팩이 담는 산출물 id 와 맞아야 닿은 출처로 센다.
             */
            static string makeOriginID( const string& absPath )
            {
                const AbsolutePath& contentRoot = engine::getSubsystem<AssetPaths>().getRootFolderPath();
                const string        assetID     = AssetPaths::toContentAssetID( contentRoot, absPath );
                if ( assetID.empty() )
                {
                    // 훑기가 콘텐츠 뿌리 셋 아래에서 낸 파일이라 오지 않는 자리다. 경로 그대로면 어떤 닿은 id 와도 맞지 않아 경고가 빠질 뿐이다.
                    SW_LOG_ERROR_ID( "ShaderCooker.OriginOutsideRoot", "Shader cook: '%#' is not under the content root '%#' - its requests have no asset origin", absPath, contentRoot.str() );
                    return PathText::normalizePath( absPath ).str();
                }
                return PathText::normalizePath( assetID ).str();
            }

            /**
             * @brief 훑는 콘텐츠 하위 트리 @p rootDir 와 같은 자리의 파생 뿌리 폴더(`imported/<콘텐츠 상대 경로>`)입니다. @p rootDir 가 콘텐츠 루트 밖이면 빈 경로입니다.
             * @details 임포트 산출물(모델이 만든 머티리얼)은 파생 뿌리에 있어 콘텐츠 트리만 훑으면 그 변형을 굽지 않는다. 그러면 배포에서만 바이너리가 없어 배치가 빠진다.
             *          언리얼 쿠커가 쿠킹하는 모든 패키지의 머티리얼 셰이더 맵을 모으는 것과 같은 범위다.
             */
            static AbsolutePath findImportedMirror( const AbsolutePath& rootDir )
            {
                const AbsolutePath& contentRoot = engine::getSubsystem<AssetPaths>().getRootFolderPath();
                if ( contentRoot.empty() || PathText::isPathUnderRoot( contentRoot.str(), rootDir.str(), RootInclusion::IncludeRoot ) == false )
                    return {};
                string relative; // 콘텐츠 루트 자신이면 빈 글이다
                (void)PathText::tryMakePathUnderRoot( contentRoot.str(), rootDir.str(), relative );
                return AssetPaths::joinContentPath( contentRoot, relative.empty() ? string( AssetPaths::kImportedDomain ) : AssetPaths::makeAssetID( AssetPaths::kImportedDomain, relative ) );
            }

            /** @brief 두 define 목록을 합칩니다 — 같은 이름은 오른쪽 값으로 바꾼다(런타임 PSO 변형과 같은 함수 `MaterialPermutation::mergeDefine`). */
            static vector<string> mergeDefines( const vector<string>& listLeft, const vector<string>& listRight )
            {
                vector<string> listMerged = listLeft;
                for ( const string& define : listRight )
                {
                    if ( VectorUtil::contains( listMerged, define ) == false )
                        MaterialPermutation::mergeDefine( listMerged, define );
                }
                return listMerged;
            }

            /**
             * @brief 머티리얼이 런타임에 낼 수 있는 define 목록 전부입니다 — 에셋 상태 하나 + 런타임에 바꿀 수 있는 정적 스위치(`bShaderFeature="0"`)의 켬/끔 조합.
             * @details 유니티의 shader_feature(쓰는 변형만) · multi_compile(모든 변형) 구분과 같다. 조합은 런타임 PSO 미리 만들기와 같은 함수
             *          (`Material::collectRuntimeSwitchVariants` — `setStaticSwitch` 뒤의 `getCachedShaderDefines` 와 같은 정의)로 만든다. 상한(`Material::kMaxRuntimeStaticSwitchCount`)을
             *          넘으면 그 함수가 오류를 남기고 에셋 상태만 낸다.
             */
            static void collectMaterialRuntimeDefines( const Material& material, vector<vector<string>>& outListDefine )
            {
                vector<uint64> listPermutationHash;
                material.collectRuntimeSwitchVariants( outListDefine, listPermutationHash );
            }

            /**
             * @brief 패스 스테이지 목록 @p stages(`RenderPassKindInfo::enumerateShaderStages` — 런타임 `FramePSOManager` 와 같은 답)의 요청을 더합니다. 컴퓨트 구현은 에뮬 백엔드가 픽셀 구현을 쓰므로 함께 굽는다.
             * @param roleMask 패스 셰이더가 읽어도 되는 엔진 역할입니다 — 쿠커가 리플렉션과 대조한다(`ShaderBatchCooker`, 런타임 PSO 검사와 같은 값).
             */
            static void appendPassStages( RequestList& outListRequest, const RenderPassShaderStages& stages, const vector<string>& listOrigin, uint64 roleMask )
            {
                if ( stages._computeImplementation.has_value() )
                {
                    const RenderPassShaderStage& computeStage = *stages._computeImplementation;
                    appendRequestUnique( outListRequest, computeStage._shaderPath, computeStage._entryPoint, computeStage._stage, computeStage._listDefine, listOrigin, roleMask );
                }
                // 패스 XML 이 지오메트리 · 헐 · 도메인을 적은 PSO 는 그 스테이지가 없는 백엔드가 만들지 않으니 VS · PS 도 그 형식에 굽지 않는다.
                PipelineUse use;
                for ( const RenderPassShaderStage& stage : stages._listStage )
                {
                    use._stages |= ShaderStageInfo::toFlag( stage._stage );
                }
                for ( const RenderPassShaderStage& stage : stages._listStage )
                {
                    appendRequestUnique( outListRequest, stage._shaderPath, stage._entryPoint, stage._stage, stage._listDefine, listOrigin, roleMask, use );
                }
            }

            /** @brief 1) 렌더 파이프라인 XML(`pipeline` 폴더)의 패스마다 셰이더 요청을 더하고, 씬 메시 패스는 머티리얼과 곱할 목록에 넣습니다. */
            [[nodiscard]] static bool collectPipelinePassRequests( const AbsolutePath& rootDir, const EngineDefaultAssets& engineDefaultAssets, vector<MeshPassInfo>& outListMeshPass,
                                                                   RequestList& outListRequest )
            {
                vector<AbsolutePath> listXMLFile;
                // 폴더가 없으면 요청이 없다. 도중에 멈춘 목록은 셰이더를 빠뜨린 채 쿠킹하므로 실패다(경로는 collectContentFiles 가 알린다 — 작업 도메인 `scratch` 는 콘텐츠가 아니라 뺀다).
                if ( FileUtil::isFolder( rootDir ) && AssetPaths::collectContentFiles( rootDir, ".xml", listXMLFile ) == false )
                    return false;
                bool bAllRead = true;
                for ( const AbsolutePath& xmlPath : listXMLFile )
                {
                    const string normXML = PathText::normalizeSeparators( xmlPath.str() );
                    if ( normXML.find( "pipeline/" ) == string::npos && normXML.find( "pipeline.xml" ) == string::npos )
                        continue;

                    const vector<string> pipelineOrigin{ makeOriginID( xmlPath.str() ) };
                    RenderPipelineAsset  pipelineResource;
                    // 디스크로 훑은 소스 파일이다 — 디스크 입구로 읽는다(에셋 입구는 OS 경로를 받지 않는다).
                    if ( pipelineResource.loadFromDiskFile( xmlPath ) == false )
                    {
                        // 못 읽은 파이프라인(밝히지 않은 장치 능력 포함)을 건너뛰면 쿠킹이 성공하고 배포에서만 고르지 못한다. 남은 파일도 읽어 오류를 한 번에 모은다(머티리얼과 같다).
                        SW_LOG_ERROR_ID( "ShaderCooker.PipelineUnreadable", "Shader cook: pipeline '%#' could not be read - the cook fails instead of dropping its passes", xmlPath.str() );
                        bAllRead = false;
                        continue;
                    }
                    // 기능마다 패스가 있거나 일부러 뺐다고 적어야 한다. 새 효과를 한 파이프라인에만 넣으면 다른 파일에서 그 효과가 말없이 빠진다.
                    const RenderPipelineFeature undeclared = pipelineResource.findUndeclaredFeature();
                    if ( undeclared != RenderPipelineFeature::Count )
                    {
                        SW_LOG_ERROR_ID( "ShaderCooker.PipelineFeatureUndeclared", "Shader cook: pipeline '%#' has no pass for %# - add the pass or list it in _listUnsupportedFeature", xmlPath.str(),
                                         getEnumName( undeclared ) );
                        bAllRead = false;
                    }

                    for ( const RenderGraphPassDesc& pass : pipelineResource.getGraphPass() )
                    {
                        // 셰이더 경로와 define 은 런타임 PSO 생성(FramePSOManager::makePassPSODesc)과 같은 함수로 정한다. 경로는 XML 의
                        // `_shaderPath`, 비어 있으면 패스 종류 표의 기본 셰이더다. define 은 XML 퍼뮤테이션 + 패스 define(G버퍼의
                        // `SW_PASS_GBUFFER=1` 처럼 C++ 이 얹는 것)이다. 패스 종류는 로드 때 enum 으로 해석한 값을 본다.
                        const RenderPassShaderSelection passShader = RenderPassKindInfo::selectShader( pass._type, &pass, &pass, engineDefaultAssets );
                        if ( passShader._shaderPath.empty() )
                            continue;
                        const RenderPassShaderStages passStages =
                            RenderPassKindInfo::enumerateShaderStages( pass._type, &pass, &pass, pipelineResource.getDesc()._listAttachment, engineDefaultAssets );

                        // 씬 메시를 그리는 패스는 머티리얼과의 조합까지 쿠킹해야 한다(5단계).
                        if ( RenderPassKindInfo::find( pass._type ).shouldDrawSceneMeshes() )
                        {
                            MeshPassInfo passInfo;
                            passInfo._shaderPath          = passShader._shaderPath;
                            passInfo._vertexEntryPoint    = string( ShaderStageInfo::resolveEntryPoint( pass._vertexEntryPoint, ShaderStage::Vertex ) );
                            passInfo._pixelEntryPoint     = string( ShaderStageInfo::resolveEntryPoint( pass._pixelEntryPoint, ShaderStage::Pixel ) );
                            passInfo._listPermutation     = passShader._listDefine;
                            passInfo._passType            = pass._type;
                            passInfo._materialFilter      = pass._resolvedMaterialFilter;
                            passInfo._listOrigin          = pipelineOrigin;
                            passInfo._bUsesMaterialShader = RenderPassKindInfo::find( pass._type ).usesMaterialShader();
                            passInfo._bAppliesViewMode    = RenderPassKindInfo::find( pass._type ).shouldApplyViewMode();
                            passInfo._bHasPixelStage      = passStages.hasStage( ShaderStage::Pixel );
                            outListMeshPass.push_back( std::move( passInfo ) );
                        }
                        appendPassStages( outListRequest, passStages, pipelineOrigin, RenderPassKindInfo::find( pass._type ).getReadableRoleMask( pass ) );
                        appendInternalSlotMeshPasses( pass, pipelineResource, engineDefaultAssets, pipelineOrigin, outListMeshPass, outListRequest );
                        // 디퍼드 조명의 타일 종류 변형 — 런타임(FramePSOManager::createPassPSOs)과 같은 함수로 define 을 정하고 정점 진입점은 타일 사각형(VSTile)이다.
                        for ( uint32 tileClass = 0; pass._type == RenderPassKind::Lighting && tileClass < kDeferredTileClassCount; ++tileClass )
                        {
                            const RenderPassShaderSelection tileShader = pass.selectDeferredTileShader( tileClass, engineDefaultAssets );
                            appendRequestUnique( outListRequest, tileShader._shaderPath, kDeferredTileVertexEntryPoint, ShaderStage::Vertex, tileShader._listDefine, pipelineOrigin,
                                                 RenderPassKindInfo::find( pass._type ).getReadableRoleMask( pass ) );
                            appendRequestUnique( outListRequest, tileShader._shaderPath, ShaderStageInfo::resolveEntryPoint( pass._pixelEntryPoint, ShaderStage::Pixel ), ShaderStage::Pixel, tileShader._listDefine,
                                                 pipelineOrigin, RenderPassKindInfo::find( pass._type ).getReadableRoleMask( pass ) );
                        }
                    }
                    // 모듈 확장 패스의 프로그램(ExtensionRenderPass) — 모듈이 런타임에 고르는 셰이더라 파이프라인 XML 이 `_listExtensionShader` 로 선언한다. 진입점 · define 은 기본 한 벌이다.
                    for ( const AssetRef<ShaderSourceAsset>& moduleShader : pipelineResource.getDesc()._listExtensionShader )
                    {
                        appendRequestUnique( outListRequest, moduleShader.path(), ShaderStageInfo::find( ShaderStage::Vertex )._pEntryPoint, ShaderStage::Vertex, {}, pipelineOrigin );
                        appendRequestUnique( outListRequest, moduleShader.path(), ShaderStageInfo::find( ShaderStage::Pixel )._pEntryPoint, ShaderStage::Pixel, {}, pipelineOrigin );
                    }
                }
                return bAllRead;
            }

            /**
             * @brief 1-1) 파이프라인 패스 @p pass 를 대신 그리는 내부 슬롯(`_targetSourceType` 이 그 종류 — 깊이 프리패스 뒤의 `ForwardOpaqueNoDepthWrite`)의 메시 패스입니다.
             * @details 내부 슬롯은 서술 없이 표로 셰이더를 고르지만 화면 속도 쓰기는 대신 그리는 패스의 출력 선언이 정한다(`RenderPassKindInfo::selectShader` 의 대상 서술).
             *          런타임(`FramePSOManager::makePassPSODesc`)이 같은 대상 서술로 고르므로, 그 선언이 속도를 쓸 때의 define 조합을 여기서 더한다 — 표 단계(2)는 속도 없는 조합을 낸다.
             */
            static void appendInternalSlotMeshPasses( const RenderGraphPassDesc& pass, const RenderPipelineAsset& pipeline, const EngineDefaultAssets& engineDefaultAssets, const vector<string>& listOrigin,
                                                      vector<MeshPassInfo>& outListMeshPass, RequestList& outListRequest )
            {
                for ( uint32 typeIndex = 0; typeIndex < kRenderPassKindCount; ++typeIndex )
                {
                    const RenderPassKind      slotType = static_cast<RenderPassKind>( typeIndex );
                    const RenderPassKindInfo& slotInfo = RenderPassKindInfo::find( slotType );
                    if ( slotInfo.getTargetSourceType() != pass._type || RenderPassKindInfo::writesVelocityTo( slotType, &pass ) == false || slotInfo.getDefaultShader() == nullptr )
                        continue;
                    const RenderPassShaderSelection slotShader = RenderPassKindInfo::selectShader( slotType, nullptr, &pass, engineDefaultAssets );
                    const RenderPassShaderStages    slotStages = RenderPassKindInfo::enumerateShaderStages( slotType, nullptr, &pass, pipeline.getDesc()._listAttachment, engineDefaultAssets );
                    MeshPassInfo                    passInfo;
                    passInfo._shaderPath          = slotShader._shaderPath;
                    passInfo._vertexEntryPoint    = ShaderStageInfo::find( ShaderStage::Vertex )._pEntryPoint;
                    passInfo._pixelEntryPoint     = ShaderStageInfo::find( ShaderStage::Pixel )._pEntryPoint;
                    passInfo._listPermutation     = slotShader._listDefine;
                    passInfo._passType            = slotType;
                    passInfo._materialFilter      = slotInfo.getDefaultMaterialFilter();
                    passInfo._listOrigin          = listOrigin;
                    passInfo._bUsesMaterialShader = slotInfo.usesMaterialShader();
                    passInfo._bAppliesViewMode    = slotInfo.shouldApplyViewMode();
                    passInfo._bHasPixelStage      = slotStages.hasStage( ShaderStage::Pixel );
                    outListMeshPass.push_back( std::move( passInfo ) );
                    appendPassStages( outListRequest, slotStages, listOrigin, slotInfo.getReadableRoleMask() );
                }
            }

            /**
             * @brief 2) 패스 종류 표(RenderPassKindInfo)의 엔진 셰이더입니다. 런타임이 패스 서술 없이도 만드는 PSO 의 셰이더다.
             * @details 컴퓨트 패스는 CSMain, 나머지는 VSMain · PSMain 을 define 없이 쿠킹한다. 런타임(FrameRenderer::ensurePassResources)은 로드한
             *          파이프라인과 무관하게 표의 모든 패스 종류로 엔진 PSO 를 만들고, 씬 메시 패스면 그 위에 머티리얼 · 뷰 모드 변형을 얹는다.
             *          파이프라인에 그 종류가 없으면 서술 없이 표만으로 만든다 — 그 메시 패스도 5) 의 곱에 넣는다. XML 에 나오는 패스만 곱하면
             *          어느 파이프라인에도 없는 종류의 변형이 빠진다.
             */
            static void collectPassTypeTableRequests( const EngineDefaultAssets& engineDefaultAssets, vector<MeshPassInfo>& outListMeshPass,
                                                      RequestList& outListRequest )
            {
                for ( uint32 typeIndex = 0; typeIndex < kRenderPassKindCount; ++typeIndex )
                {
                    const RenderPassKind      passType = static_cast<RenderPassKind>( typeIndex );
                    const RenderPassKindInfo& info     = RenderPassKindInfo::find( passType );
                    // 파이프라인 퍼뮤테이션을 요구하는 패스는 1) 의 파이프라인 패스로만 쿠킹한다(런타임도 서술 없이는 만들지 않는다).
                    if ( info.getDefaultShader() == nullptr || info.needsPassDesc() )
                        continue;
                    // 스테이지 · define 은 런타임이 서술 없이 만드는 엔진 PSO 와 같은 함수다(표의 패스 define 포함 — 간접 인자 되돌리기 같은 같은 파일의 다른 커널, FSR 의 RCAS).
                    // 빈 목록으로 쿠킹하면 패스 define 이 있는 종류는 런타임이 찾는 해시를 아무도 쿠킹하지 않아 Shipping 에서 PSO 가 없다.
                    const RenderPassShaderStages tableStages = RenderPassKindInfo::enumerateShaderStages( passType, nullptr, nullptr, {}, engineDefaultAssets );
                    if ( info.shouldDrawSceneMeshes() )
                    {
                        const RenderPassShaderSelection passShader = RenderPassKindInfo::selectShader( passType, nullptr, nullptr, engineDefaultAssets );
                        MeshPassInfo                    passInfo;
                        passInfo._shaderPath          = passShader._shaderPath;
                        passInfo._vertexEntryPoint    = ShaderStageInfo::find( ShaderStage::Vertex )._pEntryPoint;
                        passInfo._pixelEntryPoint     = ShaderStageInfo::find( ShaderStage::Pixel )._pEntryPoint;
                        passInfo._listPermutation     = passShader._listDefine;
                        passInfo._passType            = passType;
                        passInfo._materialFilter      = info.getDefaultMaterialFilter();
                        passInfo._bUsesMaterialShader = info.usesMaterialShader();
                        passInfo._bAppliesViewMode    = info.shouldApplyViewMode();
                        passInfo._bHasPixelStage      = tableStages.hasStage( ShaderStage::Pixel );
                        outListMeshPass.push_back( std::move( passInfo ) );
                    }
                    appendPassStages( outListRequest, tableStages, {}, info.getReadableRoleMask() );
                    // 웨이브 없는 장치의 변형 — 장치 능력은 쿠킹 때 모르므로 런타임(`FramePSOManager::createPassPSOs`)이 고를 수 있는 두 변형을 모두 굽는다.
                    if ( info.usesWaveOperations() )
                    {
                        RenderPassShaderStages noWaveStages = tableStages;
                        for ( RenderPassShaderStage& stage : noWaveStages._listStage )
                        {
                            RenderPassKindInfo::appendWaveOperationDefine( passType, false, stage._listDefine );
                        }
                        appendPassStages( outListRequest, noWaveStages, {}, info.getReadableRoleMask() );
                    }
                }
            }

            /**
             * @brief 3) 참조 칸이 말하지 못하는 엔진 셰이더 요청입니다 — define 이 붙는 VS · PS 짝, 컴퓨트, 기본이 아닌 컴퓨트 진입점.
             * @details define 없는 기본 VS · PS 만 쓰는 원본(입자 · 층 굽기)은 여기 적지 않는다. enginedefaultassets.xml 의 참조를 6) 이 모은다.
             */
            static void collectEngineShaderRequests( const EngineDefaultAssets& engineDefaultAssets, RequestList& outListRequest )
            {
                // 스프라이트는 머티리얼 셰이더라 머티리얼 없이 컴파일하면 칸 0 을 적는다(웹은 칸 수가 없으면 머티리얼 칸 읽기가 정의되지 않는다).
                const vector<string> listNoMaterialDefine{ MaterialPermutation::makeTextureCountDefine( 0 ) };
                const vector<string> listNoMaterialShader = { engineDefaultAssets._shaderSprite2D.get(), engineDefaultAssets._shaderSprite2DLit.get() };
                for ( const string& path : listNoMaterialShader )
                {
                    appendRequestUnique( outListRequest, path, ShaderStageInfo::find( ShaderStage::Vertex )._pEntryPoint, ShaderStage::Vertex, listNoMaterialDefine, {} );
                    appendRequestUnique( outListRequest, path, ShaderStageInfo::find( ShaderStage::Pixel )._pEntryPoint, ShaderStage::Pixel, listNoMaterialDefine, {} );
                }
                // 빛 쿠키 아틀라스 칸 복사(`LightCookieAtlas::makeCellPSODesc`)는 define 없는 fullscreen_blit 이다. Present 는 같은 파일을 메시지 대상 define 으로 굽고,
                // 6) 은 이미 요청된 원본을 건너뛰므로 여기 적지 않으면 배포에 그 변형이 없다.
                appendRequestUnique( outListRequest, engineDefaultAssets._shaderFullscreenBlit.get(), ShaderStageInfo::find( ShaderStage::Vertex )._pEntryPoint, ShaderStage::Vertex, {}, {} );
                appendRequestUnique( outListRequest, engineDefaultAssets._shaderFullscreenBlit.get(), ShaderStageInfo::find( ShaderStage::Pixel )._pEntryPoint, ShaderStage::Pixel, {}, {} );

                const vector<string> listEngineComputeShader = {
                    engineDefaultAssets._shaderProbeSampleCompute.get(),
                    engineDefaultAssets._shaderProbeComputeTextureWrite.get(),
                    engineDefaultAssets._shaderProbeWaterWave.get() };
                for ( const string& path : listEngineComputeShader )
                {
                    appendRequestUnique( outListRequest, path, ShaderStageInfo::find( ShaderStage::Compute )._pEntryPoint, ShaderStage::Compute, {}, {} );
                }
                // 기본이 아닌 컴퓨트 진입점.
                appendRequestUnique( outListRequest, engineDefaultAssets._shaderProbeComputeTextureWrite.get(), "csWriteSwapped", ShaderStage::Compute, {}, {} );
            }

            /**
             * @brief 4) 머티리얼 에셋(.material)마다 런타임과 같은 define 목록으로 요청을 더하고, 패스와 곱할 머티리얼 변형 목록을 만듭니다.
             * @details 셰이더 LOD 상한은 배포 설정 층(@p listLayer, 런타임과 같은 합치기)마다의 값이다. 상한마다 에셋 값과 낮은 쪽을 구우면 어느 플랫폼 · 단계든 덮는다.
             */
            [[nodiscard]] static bool collectMaterialRequests( const AbsolutePath& rootDir, const vector<ShippedRenderLayer>& listLayer, vector<MaterialVariantInfo>& outListMaterialVariant,
                                                               RequestList& outListRequest )
            {
                vector<uint32> listShaderLODCap;
                ShippedRenderLayer::collectShaderLODCaps( listLayer, listShaderLODCap );
                vector<AbsolutePath> listMaterialFile;
                // 폴더가 없으면 요청이 없다. 도중에 멈춘 목록은 머티리얼 변형을 빠뜨린 채 쿠킹하므로 실패다(경로는 collectContentFiles 가 알린다 — 작업 도메인 `scratch` 는 콘텐츠가 아니라 뺀다).
                if ( FileUtil::isFolder( rootDir ) && AssetPaths::collectContentFiles( rootDir, ".material", listMaterialFile ) == false )
                    return false;
                const AbsolutePath importedDir = findImportedMirror( rootDir ); // 아직 임포트하지 않은 자리면 폴더가 없다
                if ( importedDir.empty() == false && FileUtil::isFolder( importedDir ) && AssetPaths::collectContentFiles( importedDir, ".material", listMaterialFile ) == false )
                    return false;
                bool bAllRead = true;
                for ( const AbsolutePath& matPath : listMaterialFile )
                {
                    // 머티리얼을 직접 읽어 런타임과 같은 define 목록을 얻는다. 주의: XML 의 `_alwaysDefines` 만
                    // 손으로 긁으면 런타임이 얹는 품질 · SHADER_LOD · usage · 정적 스위치 · 멀티 컴파일이 빠져,
                    // 쿠킹된 변형이 런타임이 한 번도 요청하지 않는 해시가 된다. 같은 함수를 부르면 어긋날 자리가 없다.
                    const shared_ptr<Material> material = Material::create();
                    if ( material->loadFromDiskFile( matPath ) == false )
                    {
                        // 못 읽은 머티리얼(미지원 조합 포함)을 건너뛰면 그 변형이 빠진 채 쿠킹이 성공한다 — 배포에서만 물체가 사라진다. 남은 파일도 읽어 오류를 한 번에 모은다.
                        SW_LOG_ERROR_ID( "ShaderCooker.MaterialUnreadable", "Shader cook: material '%#' could not be read - the cook fails instead of dropping its variants", matPath.str() );
                        bAllRead = false;
                        continue;
                    }
                    if ( material->getShaderPath().empty() )
                        continue;

                    // 에셋 상태 + 런타임에 바꿀 수 있는 정적 스위치의 조합(collectMaterialRuntimeDefines)을 품질 상한마다 모은다.
                    // 쿠킹 한 번이 모든 플랫폼 · 품질 단계를 덮으므로 에셋 품질 이하의 단계를 모두 굽는다(언리얼도 플랫폼마다 모든 품질 단계를 굽는다 — r.DiscardUnusedQuality 기본 0).
                    // 단계 define 을 읽지 않는 셰이더는 진입점이 닿는 글이 같아 바이트코드를 한 번만 컴파일한다(`ShaderReachableText`).
                    // 셰이더 LOD 는 배포 설정 층의 상한마다 에셋 값과 낮은 쪽을 굽는다(같은 값은 한 번).
                    const string   originID     = makeOriginID( matPath.str() );
                    const uint32   assetQuality = static_cast<uint32>( material->getPermutations()._quality );
                    const uint32   assetLOD     = material->getPermutations()._shaderLOD;
                    vector<uint32> listShaderLOD;
                    for ( const uint32 cap : listShaderLODCap )
                    {
                        const uint32 shaderLOD = cap < assetLOD ? cap : assetLOD;
                        if ( VectorUtil::contains( listShaderLOD, shaderLOD ) == false )
                            listShaderLOD.push_back( shaderLOD );
                    }
                    vector<vector<string>> listRuntimeDefine;
                    for ( uint32 quality = 0; quality <= assetQuality; ++quality )
                    {
                        for ( const uint32 shaderLOD : listShaderLOD )
                        {
                            material->setQualityCap( static_cast<MaterialQualityLevel>( quality ), shaderLOD );
                            collectMaterialRuntimeDefines( *material, listRuntimeDefine );
                            appendMaterialVariants( *material, listRuntimeDefine, originID, outListMaterialVariant, outListRequest );
                        }
                    }
                }
                return bAllRead;
            }

            /** @brief 머티리얼 하나의 define 목록마다 변형과 VS · PS 요청을 더합니다(불투명이면 등장 디더 변형도, define 없는 레이아웃 변형도). */
            static void appendMaterialVariants( const Material& material, vector<vector<string>>& listRuntimeDefine, const string& originID, vector<MaterialVariantInfo>& outListMaterialVariant,
                                                RequestList& outListRequest )
            {
                MaterialVariantInfo variant;
                variant._shaderPath = material.getShaderPath();
                variant._listOrigin = { originID };
                // 불투명 머티리얼은 등장 디더 변형도 쿠킹한다 — 로드가 끝나 서서히 나타나는 메시가 그 변형으로 그려진다(`GPUMaterialRegistry::computePermutationHashFor`).
                const bool bCooksAppearanceDither = material.getBlendMode() != BlendMode::Transparent;
                for ( vector<string>& listDefine : listRuntimeDefine )
                {
                    variant._listDefine = std::move( listDefine );
                    outListMaterialVariant.push_back( variant );
                    // 머티리얼 셰이더로 그리는 변위 변형은 늘 헐 · 도메인을 붙인다(`RenderPassKindInfo::isMaterialTessellated`) — 테셀레이션 없는 백엔드는 이 바이너리를 쓰지 않는다.
                    PipelineUse use;
                    use._bMaterialTessellation = RenderPassKindInfo::hasMaterialDefine( &variant._listDefine, kMaterialDisplacementDefine );
                    use._stages                = ShaderStageFlag::Vertex | ShaderStageFlag::Pixel | ( use._bMaterialTessellation ? ShaderStageFlag::Hull | ShaderStageFlag::Domain : ShaderStageFlag::None );
                    const uint64 anyRole       = RenderPassKindInfo::kAnyRoleMask;
                    appendRequestUnique( outListRequest, variant._shaderPath, ShaderStageInfo::find( ShaderStage::Vertex )._pEntryPoint, ShaderStage::Vertex, variant._listDefine, variant._listOrigin, anyRole,
                                         use );
                    appendRequestUnique( outListRequest, variant._shaderPath, ShaderStageInfo::find( ShaderStage::Pixel )._pEntryPoint, ShaderStage::Pixel, variant._listDefine, variant._listOrigin, anyRole, use );
                    if ( bCooksAppearanceDither == false )
                        continue;
                    MaterialVariantInfo ditherVariant = variant;
                    ditherVariant._listDefine.push_back( string( kAppearanceDitherDefine ) );
                    appendRequestUnique( outListRequest, ditherVariant._shaderPath, ShaderStageInfo::find( ShaderStage::Vertex )._pEntryPoint, ShaderStage::Vertex, ditherVariant._listDefine,
                                         ditherVariant._listOrigin, anyRole, use );
                    appendRequestUnique( outListRequest, ditherVariant._shaderPath, ShaderStageInfo::find( ShaderStage::Pixel )._pEntryPoint, ShaderStage::Pixel, ditherVariant._listDefine,
                                         ditherVariant._listOrigin, anyRole, use );
                    outListMaterialVariant.push_back( std::move( ditherVariant ) );
                }
                // 정의 없는 변형도 — 머티리얼이 원소 레이아웃을 읽는 자리다(`Material::ensureShaderLayout` 은 define 없이 리플렉션한다). 패스 기본
                // 셰이더(forward_lit)는 위 1) 에서 이미 쿠킹되지만, 머티리얼만 쓰는 셰이더(지형 · 식생 · 물)는 여기서 쿠킹하지 않으면 Shipping 에서
                // 매니페스트를 못 찾아 XML 순서 패킹으로 남는다.
                appendRequestUnique( outListRequest, variant._shaderPath, ShaderStageInfo::find( ShaderStage::Vertex )._pEntryPoint, ShaderStage::Vertex, {}, variant._listOrigin );
                appendRequestUnique( outListRequest, variant._shaderPath, ShaderStageInfo::find( ShaderStage::Pixel )._pEntryPoint, ShaderStage::Pixel, {}, variant._listOrigin );
            }

            /**
             * @brief 5) 패스 x (머티리얼 없음 + 머티리얼) x 뷰 모드: 런타임이 실제로 요구하는 조합입니다.
             * @details FrameRenderer::createMaterialPSOVariant 는 패스 PSO 의 define 위에 머티리얼 define 을, 그 위에 뷰 모드 define 을 얹어 변형 PSO 를
             *          만든다. 런타임이 찾는 것은 셋의 합집합이고, 머티리얼이 없는 배치(ensureMaterialPSOs 의 퍼뮤테이션 없는 요청)도 패스 define 위에
             *          뷰 모드를 얹는다. 쿠킹하지 않은 조합은 Shipping 에서 PSO 생성이 실패하고 패스 PSO 로 물러나 조용히 Lit 으로 그려지거나(뷰 모드)
             *          드로우가 사라진다(머티리얼). 뷰 모드 define 은 런타임과 같은 표(`RenderViewModeInfo::find` 의 `_pShaderDefine`)에서 얻는다. Wireframe 처럼
             *          래스터라이저 상태만 바꾸는 모드는 define 이 없어 새 바이트코드가 필요 없다.
             */
            static void collectMeshPassVariantRequests( const vector<MeshPassInfo>& listMeshPass, const vector<MaterialVariantInfo>& listMaterialVariant,
                                                        RequestList& outListRequest )
            {
                // 여러 파이프라인이 같은 메시 패스(셰이더 · 진입점 · define · 성격)를 가진다 — 한 번만 머티리얼과 곱하고 출처는 묶음으로 단다(요청 수는 그대로, 반복이 줄어든다).
                vector<const MeshPassInfo*>    listUniquePass;
                vector<vector<vector<string>>> listPassOrigins;
                unordered_map<string, size_t>  mapPassIndex;
                // 고유 항목마다 이미 단 출처의 색인(`<종류><항목 번호>` 뒤에 줄바꿈으로 이은 출처 id) — 같은 출처를 목록에서 훑어 찾으면 항목마다 출처 수의 제곱이다
                // (머티리얼이 늘면 변형 하나에 출처가 쌓인다). 목록은 출처를 처음 나온 순서로 지닌다(요청 순서가 그대로다).
                unordered_set<string> uniqueOriginKey;
                const auto            appendOriginOnce = [&uniqueOriginKey]( string_view kind, size_t index, const vector<string>& listOrigin, vector<vector<string>>& inoutListOrigin )
                {
                    StringBuilder<constant::buffer::kMax512> originKeyBuilder;
                    originKeyBuilder.appendFormat( "%#%#", kind, static_cast<uint64>( index ) );
                    for ( const string& origin : listOrigin )
                    {
                        originKeyBuilder.appendFormat( "\n%#", origin );
                    }
                    if ( uniqueOriginKey.insert( string( originKeyBuilder.view() ) ).second )
                        inoutListOrigin.push_back( listOrigin );
                };
                for ( const MeshPassInfo& passInfo : listMeshPass )
                {
                    StringBuilder<constant::buffer::kMax512> keyBuilder;
                    keyBuilder.appendFormat( "%#\n%#\n%#\n%#%#%#%#\n+%#\n-%#", passInfo._shaderPath, passInfo._vertexEntryPoint, passInfo._pixelEntryPoint, static_cast<uint64>( passInfo._passType ),
                                             passInfo._bUsesMaterialShader ? "M" : "-", passInfo._bAppliesViewMode ? "V" : "-", passInfo._bHasPixelStage ? "P" : "-", passInfo._materialFilter._requiredDefine,
                                             passInfo._materialFilter._excludedDefine );
                    for ( const string& define : passInfo._listPermutation )
                    {
                        keyBuilder.appendFormat( "\n%#", define );
                    }
                    const auto [passIt, bInserted] = mapPassIndex.emplace( string( keyBuilder.view() ), listUniquePass.size() );
                    if ( bInserted )
                    {
                        listUniquePass.push_back( &passInfo );
                        listPassOrigins.emplace_back();
                    }
                    appendOriginOnce( "pass", passIt->second, passInfo._listOrigin, listPassOrigins[passIt->second] );
                }
                // 머티리얼 변형도 같다 — 서로 다른 머티리얼이 같은 셰이더 · define 을 낸다(엔진 도메인 287 개 중 고유 73 개). 출처는 머티리얼마다 묶음으로 단다.
                vector<const MaterialVariantInfo*> listUniqueVariant;
                vector<vector<vector<string>>>     listVariantOrigins;
                unordered_map<string, size_t>      mapVariantIndex;
                for ( const MaterialVariantInfo& variant : listMaterialVariant )
                {
                    StringBuilder<constant::buffer::kMax512> keyBuilder;
                    keyBuilder.append( variant._shaderPath );
                    for ( const string& define : variant._listDefine )
                    {
                        keyBuilder.appendFormat( "\n%#", define );
                    }
                    const auto [variantIt, bInserted] = mapVariantIndex.emplace( string( keyBuilder.view() ), listUniqueVariant.size() );
                    if ( bInserted )
                    {
                        listUniqueVariant.push_back( &variant );
                        listVariantOrigins.emplace_back();
                    }
                    appendOriginOnce( "variant", variantIt->second, variant._listOrigin, listVariantOrigins[variantIt->second] );
                }
                for ( size_t passIndex = 0; passIndex < listUniquePass.size(); ++passIndex )
                {
                    const MeshPassInfo& passInfo = *listUniquePass[passIndex];
                    // 표의 패스(빈 묶음, 늘 필요)와 같은 패스면 파이프라인 출처를 곱한 묶음은 모두 머티리얼 묶음만 든 것을 품는다. 판정(`isAnyOriginReached`)이 같아 빈 묶음 하나만 곱한다.
                    const bool                   bAlwaysNeeded  = VectorUtil::contains( listPassOrigins[passIndex], vector<string>{} );
                    const vector<vector<string>> listPassOrigin = bAlwaysNeeded ? vector<vector<string>>{ vector<string>{} } : listPassOrigins[passIndex];
                    vector<MeshDrawVariant>      listDrawVariant;
                    vector<OriginGroup>          listPassGroup;
                    for ( const vector<string>& passOrigin : listPassOrigin )
                    {
                        listPassGroup.push_back( makeOriginGroup( outListRequest, passOrigin ) );
                    }
                    listDrawVariant.push_back( MeshDrawVariant{ passInfo._shaderPath, passInfo._listPermutation, passInfo._bHasPixelStage, false, std::move( listPassGroup ) } );
                    for ( size_t variantIndex = 0; variantIndex < listUniqueVariant.size(); ++variantIndex )
                    {
                        const MaterialVariantInfo& variant = *listUniqueVariant[variantIndex];
                        // 패스가 그리지 않는 머티리얼(외곽선 패스 · 외곽선을 켜지 않은 머티리얼)은 런타임도 변형을 만들지 않는다.
                        if ( passInfo._materialFilter.shouldDraw( &variant._listDefine ) == false )
                            continue;
                        // 후처리 머티리얼은 메시에 붙지 않는다 — 풀스크린 VS · PS(정의 없는 변형, 4 단계)만 쓴다(`FramePostProcessMaterials` 의 확장 프로그램 PSO).
                        if ( VectorUtil::contains( variant._listDefine, string( kMaterialDomainPostProcessDefine ) ) )
                            continue;
                        // 머티리얼 셰이더를 쓰는 패스만 .hlsl 을 갈아탄다. 그림자 · 뎁스는 자기 셰이더에 define 만 얹고, 모양을 머티리얼이 정하는
                        // 배치(알파 컷오프 · 정점 변형)만 머티리얼 셰이더로 그린다(createMaterialPSOVariant 와 같은 판정).
                        const bool    bMaterialDepthShader = RenderPassKindInfo::find( passInfo._passType ).usesMaterialShaderForDepth( &variant._listDefine );
                        const string& shaderPath           = ( passInfo._bUsesMaterialShader || bMaterialDepthShader ) ? variant._shaderPath : passInfo._shaderPath;
                        const bool    bHasPixelStage =
                            bMaterialDepthShader ? RenderPassKindInfo::find( passInfo._passType ).hasMaterialDepthPixelStage( &variant._listDefine )
                                                    : ( passInfo._bHasPixelStage || RenderPassKindInfo::find( passInfo._passType ).needsAppearanceDitherPixelStage( &variant._listDefine ) );
                        const bool          bTessellates = RenderPassKindInfo::find( passInfo._passType ).isMaterialTessellated( &variant._listDefine );
                        vector<OriginGroup> listOriginGroup;
                        listOriginGroup.reserve( listPassOrigin.size() * listVariantOrigins[variantIndex].size() );
                        for ( const vector<string>& passOrigin : listPassOrigin )
                        {
                            for ( const vector<string>& variantOrigin : listVariantOrigins[variantIndex] )
                            {
                                listOriginGroup.push_back( makeOriginGroup( outListRequest, mergeDefines( passOrigin, variantOrigin ) ) );
                            }
                        }
                        listDrawVariant.push_back( MeshDrawVariant{ shaderPath, mergeDefines( passInfo._listPermutation, variant._listDefine ), bHasPixelStage, bTessellates,
                                                                    std::move( listOriginGroup ) } );
                    }

                    for ( const MeshDrawVariant& drawVariant : listDrawVariant )
                    {
                        if ( drawVariant._shaderPath.empty() )
                            continue;
                        appendMeshPassRequest( outListRequest, passInfo, drawVariant, drawVariant._listDefine );
                        if ( passInfo._bAppliesViewMode == false )
                            continue;
                        for ( const RenderViewMode viewMode : EnumRange<RenderViewMode>{} )
                        {
                            const utf8* pViewModeDefine = RenderViewModeInfo::find( viewMode )._pShaderDefine;
                            if ( pViewModeDefine == nullptr )
                                continue;
                            appendMeshPassRequest( outListRequest, passInfo, drawVariant, mergeDefines( drawVariant._listDefine, { string( pViewModeDefine ) } ) );
                        }
                    }
                }
            }

            /**
             * @brief 4-1) 배포 계열 파이프라인마다 머티리얼 변형을 모두 그리는지 봅니다(`RenderPipelineAsset::findMissingMaterialPass`). 그리지 못하면 쿠킹 오류입니다.
             * @details 런타임은 패스가 없는 기능을 조용히 빼고 그려 그 플랫폼 기기에서만 효과가 사라진다. 후처리 머티리얼은 메시에 붙지 않아 묻지 않는다.
             *          파이프라인 목록은 설정 층(바탕 · 플랫폼 × 품질 단계, `ShippedRenderLayer::collect`)의 계열 합집합이다. 구운 머티리얼은 모든 플랫폼의 계열이 그린다.
             */
            [[nodiscard]] static bool validateShippedPipelinesDrawMaterials( const vector<ShippedRenderLayer>& listLayer, const vector<MaterialVariantInfo>& listMaterialVariant )
            {
                vector<string> listPipelinePath;
                ShippedRenderLayer::collectPipelinePaths( listLayer, listPipelinePath );
                bool                  bAllDrawn = true;
                unordered_set<string> reportedKey; // 같은 머티리얼의 변형(정적 스위치 · 디더)이 같은 줄을 되풀이하지 않게
                for ( const string& pipelinePath : listPipelinePath )
                {
                    RenderPipelineAsset pipeline;
                    if ( pipeline.load( AssetID{ string_view( pipelinePath ) }, SerializeFormat::XML ) == false )
                    {
                        SW_LOG_ERROR_ID( "ShaderCooker.ShippedPipelineUnreadable", "Shader cook: shipped pipeline '%#' (an engine config _listRenderPipeline entry) could not be read", pipelinePath );
                        bAllDrawn = false;
                        continue;
                    }
                    for ( const MaterialVariantInfo& variant : listMaterialVariant )
                    {
                        if ( VectorUtil::contains( variant._listDefine, string( kMaterialDomainPostProcessDefine ) ) )
                            continue;
                        const utf8* pMissing = pipeline.findMissingMaterialPass( variant._listDefine );
                        if ( pMissing == nullptr )
                            continue;
                        bAllDrawn                                           = false;
                        const string&                            materialID = variant._listOrigin.front();
                        StringBuilder<constant::buffer::kMax512> key;
                        key.appendFormat( "%#\n%#\n%#", materialID, pipelinePath, pMissing );
                        if ( reportedKey.insert( string( key.view() ) ).second == false )
                            continue;
                        SW_LOG_ERROR_ID( "ShaderCooker.MaterialFeatureNotDrawn",
                                         "Shader cook: material '%#' needs '%#' but the shipped pipeline '%#' has no pass that draws it - add the pass to that pipeline or drop the feature from the material",
                                         materialID, pMissing, pipelinePath );
                    }
                }
                return bAllDrawn;
            }

            /**
             * @brief 6) 글 에셋(`AssetReferenceFields` — 경로 칸은 리플렉션이 낸 표 하나)이 가리키는 셰이더 원본 가운데 1) ~ 5) 가 요청하지 않은 것을 기본 VS · PS 로 더합니다.
             * @details 새 셰이더 칸을 손 목록에 적지 않아도 Shipping 에서 바이너리가 빠지지 않는다(언리얼 쿠커가 패키지 참조를 따라 쿠킹 목록을 넓히는 자리). 출처는 참조한 글 에셋이다.
             *          진입점 · define 은 확장 셰이더(`_listExtensionShader`)와 같은 기본 한 벌이다. 참조 칸은 스테이지를 말하지 않아, 컴퓨트 전용 원본을 글로만 가리키면
             *          VS 진입점이 없어 쿠킹 오류로 멈춘다(조용히 빠지지 않는다). 그런 원본은 3) 에 적는다.
             */
            [[nodiscard]] static bool collectReferencedShaderRequests( const AbsolutePath& rootDir, RequestList& outListRequest )
            {
                const AssetReferenceFields& rules = AssetReferenceFields::getProjectRules();
                unordered_set<string>       setRequestedShader; // 1) ~ 5) 가 요청한 원본만 — 여기서 더한 원본도 다른 글 에셋의 출처를 받는다
                for ( const ShaderCookRequest& request : outListRequest._list )
                {
                    setRequestedShader.insert( request._shaderPath );
                }
                bool bAllRead = true;
                for ( const string& extension : rules.getTextExtensions() )
                {
                    vector<AbsolutePath> listFile;
                    // 도중에 멈춘 목록은 셰이더를 빠뜨린 채 쿠킹하므로 실패다(1 · 4 단계와 같다).
                    if ( FileUtil::isFolder( rootDir ) && AssetPaths::collectContentFiles( rootDir, extension, listFile ) == false )
                        return false;
                    for ( const AbsolutePath& filePath : listFile )
                    {
                        const string originID = makeOriginID( filePath.str() );
                        if ( rules.isReferrer( originID ) == false ) // 리다이렉트 표의 옛 id · 검사하지 않는 도메인 · 임포트 산출물은 참조가 아니다
                            continue;
                        string text;
                        if ( FileUtil::readTextFile( filePath, text ).has_value() == false )
                        {
                            SW_LOG_ERROR_ID( "ShaderCooker.ReferrerUnreadable", "Shader cook: '%#' could not be read - the cook fails instead of dropping the shaders it references", filePath.str() );
                            bAllRead = false;
                            continue;
                        }
                        vector<AssetReference> listReference;
                        rules.extract( text, AssetReferenceFields::getSyntaxOf( originID ), listReference );
                        for ( const AssetReference& reference : listReference )
                        {
                            // 검사하지 않는 도메인(`scratch/` 의 실행마다 사본)을 가리키는 참조는 쿠킹할 원본이 아니다(팩 쿠커의 참조 따라가기와 같은 거르기).
                            const bool bShader = AssetRefBase::isPathOfTarget( reference._path, ShaderSourceAsset::kAssetType ) && rules.isChecked( reference._path );
                            if ( bShader == false || ContainerUtil::contains( setRequestedShader, reference._path ) )
                                continue;
                            appendRequestUnique( outListRequest, reference._path, ShaderStageInfo::find( ShaderStage::Vertex )._pEntryPoint, ShaderStage::Vertex, {}, { originID } );
                            appendRequestUnique( outListRequest, reference._path, ShaderStageInfo::find( ShaderStage::Pixel )._pEntryPoint, ShaderStage::Pixel, {}, { originID } );
                        }
                    }
                }
                return bAllRead;
            }

            [[nodiscard]] static bool collectAllRequests( const AbsolutePath& rootDir, vector<ShaderCookRequest>& outListRequest )
            {
                // 엔진 셰이더 경로는 데이터(enginedefaultassets.xml)에만 있다 — 못 읽으면 쿠킹 목록을 만들 수 없다(이유는 loadFromAsset 가 남긴다).
                const unique_ptr<EngineDefaultAssets> loadedAssets = EngineDefaultAssets::load();
                if ( loadedAssets == nullptr )
                    return false;
                vector<MeshPassInfo>        listMeshPass;
                vector<MaterialVariantInfo> listMaterialVariant;
                RequestList                 requests{ outListRequest, {}, {}, {}, {}, {} };
                for ( uint32 index = 0; index < static_cast<uint32>( outListRequest.size() ); ++index ) // 부르는 쪽이 넘긴 요청도 색인한다
                {
                    const ShaderCookRequest& existing = outListRequest[index];
                    requests._mapIndex.emplace( makeRequestKey( existing._shaderPath, existing._entryPoint, existing._stage, existing._permutationHash ), index );
                    for ( const ShaderCookRequest::OriginAssets& pOrigin : existing._listOrigin )
                    {
                        requests._setRequestOrigin.insert( makeRequestOriginKey( index, findOrAddOriginGroupID( requests, *pOrigin ) ) );
                    }
                }
                if ( collectPipelinePassRequests( rootDir, *loadedAssets, listMeshPass, requests ) == false )
                    return false;
                collectPassTypeTableRequests( *loadedAssets, listMeshPass, requests );
                collectEngineShaderRequests( *loadedAssets, requests );
                vector<ShippedRenderLayer> listLayer;
                if ( ShippedRenderLayer::collect( listLayer ) == false || collectMaterialRequests( rootDir, listLayer, listMaterialVariant, requests ) == false ||
                     validateShippedPipelinesDrawMaterials( listLayer, listMaterialVariant ) == false )
                    return false;
                collectMeshPassVariantRequests( listMeshPass, listMaterialVariant, requests );
                return collectReferencedShaderRequests( rootDir, requests ); // 앞 단계가 모두 요청한 뒤라야 남은 원본만 고른다
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool ShaderCookRequestCollector::collectAllRequests( const AbsolutePath& rootDir, vector<ShaderCookRequest>& outListRequest )
    {
        return ShaderCookRequestCollectorInternal::collectAllRequests( rootDir, outListRequest );
    }
} // namespace sw
