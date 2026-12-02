# MSAA plan (2026-12-01, not started in code)

Why: with resscale 2 on a 1440p display there is no supersampling; FXAA can't stop thin lines and lights shimmering (episode 22 opening, replays\ep22_open.txt). User chose MSAA.

Design: a multisampled twin per EDRAM target (`Rt` in host/xenos.cpp ~2255), single-sample texture stays authoritative for everything else.
- Rt gets msTex/msRtv/msDsv/msSrv(+stencil srv) and `ms` state: 0 = SS newer (or no twin), 1 = equal, 2 = MS newer.
- Twin only for wide targets (pitch >= 960) and capped height (~736 guest rows: real targets are allocated 2048 rows); a draw uses MS only if its scissor fits the twin. RTV and DSV twins of one pitch must have equal sizes.
- issue_draw (~4535): MS when colour bound and (depth bound or a colour Rt has ms==2), or depth-only into a depth Rt that already has a twin (UE3 z-prepass). Upsample twins with ms==0 first; mark ms=2 after. SS draws: resolve (rt_ss) first, mark ms=0 if writing.
- rt_ss (MS->SS): shader resolve (Texture2DMS average; ResolveSubresource needs equal sizes). Depth: SV_Depth from sample 0, stencil rebuilt with 8 bit-masked passes (no SV_StencilRef). Upsample SS->MS the same way.
- Call rt_ss before reads: do_resolve blits (src->srv, stencilSrv), sync_depth_alias (c->srv), sync_color_alias (src->tex/srv). After full SS overwrites (alias carries) set ms=0.
- Clears (fast_clear, stencil clear, depth_clear_rects, resolve colour/depth clears): apply to SS always and to MS when ms != 0; state unchanged.
- Setting: ini `msaa = 0/2/4/8`, launcher, Options menu; check CheckMultisampleQualityLevels per format.
- Verify: episode 22 opening, priestess wall (STE_A0110-0111.xxx:450-560), episode 1 replay for regressions and fps.

Also pending from this session (uncommitted in host/xenos.cpp): surface mips (consider dropping the point-tap part, ASURA_NOSURFMIPPOINT), sparse texture hash, ASURA_PSREPLACE, ASURA_FILTERLOG, ASURA_MIPLOG, ASURA_LODBIAS, surface dump fix for mip-mapped surfaces; none documented in NOTES.md yet.
