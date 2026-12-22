# Patent research: the multi-scale content-aware fill

Claim-level record of the 2026-12-22 check behind `src/core/multiscale_inpaint.cpp` (GitHub #868; design in [healing-remove-object.md](healing-remove-object.md), binding rule in [legal-constraints-filters.md](legal-constraints-filters.md) "Content-aware fill and exemplar inpainting"). Continues [patent-research-inpainting.md](patent-research-inpainting.md). An engineering record of the design, of published claim text read on Google Patents or in the US patent office's page images, and of dated earlier publications.

## Why

Issue #868 reported Remove Object as weak on real photos next to PhotoDemon. The rule of 2026-09-22 made every patch search independent of every other patch and kept the whole fill at full resolution. The claims were read again, word by word and with their families, to see what they require.

## Earlier publications (read from the papers)

- **Ashikhmin, "Synthesizing Natural Textures"**, ACM Symposium on Interactive 3D Graphics, March 2001, pp. 217-226. Keeps an array of source locations for the output pixels; the candidates for a pixel are its neighbours' source locations, each shifted to continue at the pixel (its figure 4); additional passes redo every pixel with the full square neighbourhood, starting from the previous result. A random valid place appears only as the replacement for a candidate that falls outside the source.
- **Harrison, "A Non-Hierarchical Procedure for Re-Synthesis of Complex Textures"**, WSCG 2001, pp. 190-197. Pixel-by-pixel best fit over the whole input with a map of source locations, a fill order by priority, and removing an object from a picture as an application. It does not describe reusing neighbours' source places. Harrison's 2005 Monash thesis, "Image Texture Tools", could not be obtained (the university's record is restricted), so nothing here rests on it.
- **Wei and Levoy 2000** and **Efros and Leung 1999** ([record](patent-research-inpainting.md)): multi-resolution synthesis that compares colors of the coarser result, and non-parametric sampling.
- **Wexler, Shechtman and Irani, "Space-Time Video Completion"**, CVPR 2004: averages overlapping best patches, repeated over scales. The authors' page marks it patent pending. Searches by inventor and owner found no granted patent on it (Yeda's US 8542908 B2, to 2030-05-09, is another method and needs a completeness measure), so its outcome is open and the averaging step is left out.

## Claims read

- **US 8285055 B1, Adobe** (priority 2008-09-10, expires 2031-04-09). Independent claims 1, 22 and 23 each need iterative evaluations in which a mapping comes from the mappings of nearby pixels AND a further mapping is obtained by PERTURBING that one. Dependent claims 12 and 26 describe a random search that favours small distances more than uniform sampling would, and claim 20 lists random, deterministic and arbitrary perturbation. A uniformly random place next to reused neighbours is therefore not clearly outside the claims.
- **US 8811749 B1, Adobe**, the continuation (expires 2029-04-27; missing from the earlier record). Claims 1, 7 and 13 need NO iteration: a mapping is propagated from one patch to a second, the propagated mapping is perturbed, and one of the two is assigned. Running once instead of repeatedly is no distinction; not perturbing is.
- **US 8571328 B2, Adobe** (priority 2010-08-16, expires 2031-10-19). Claims 1, 17, 18 and 21 need evaluation of nearby pixels' mappings and of random perturbations; claim 25 needs two listed heuristics and a heap of the k best patches.
- **US 8861869 B2, Adobe** (priority 2010-08-16). Claims 1 and 11 need random perturbation; claim 16 needs enrichment along a graph of k offsets per patch.
- **US 8340463 B1** (to 2031-10-24) and **US 8233739 B1** (to 2031-05-21), Adobe: a division into a regular grid of patches with candidate sets and compatible groupings, and patches reassigned from a previously generated set of jittered versions.
- **US 8355592 B1, Adobe** (to 2031-08-12). Claims 1, 27, 28 and 31 need an identified feature constraint defined by the equation of a line.
- **US 9396530 B2, Adobe** (to 2034-10-15): a patch coordinate map computed at a downsampled resolution, upsampled, and used to place content at the original one. **US 10719913 B2, Adobe** (priority 2016-10-05): patch assignments carried across a scaling operation.
- **US 8861868 B2, Adobe** (to 2032-10-19): geometric or photometric patch transforms with gradient-domain blending. **US 10586311 / US 10706509, Adobe** (into 2038) and **US 11823313, Adobe**: a user-customised sampling region and related controls.
- **US 9117290 B2, Samsung** (to 2033-10-28). Claims 4 and 13: candidate pixels for a hole pixel combined with weights determined from neighbouring pixels.
- **US 8073292 B2** (to 2029-02-17): an estimated direction and computed values. **US 9881354 B2, Microsoft** (to 2032): predicting completion quality for cropping. **US 10776982 B2** (to 2038): surface textures of 3D models.
- **Microsoft US 8068117, US 7567254, US 7643034, US 7733350, US 7817161, US 7817160 and US 7755645** (texture synthesis and image completion): all lapsed for unpaid fees between 2018 and 2022.

Read the same day from the page images the US patent office publishes, because Google Patents refused every request (expiry dates here are worked out from the filing date and the printed term adjustment):

- **US 9330476 B2, Adobe** (filed 2009-05-21, to about 2032-06-30). Claims 1, 12 and 17 need a semantic mark the user places on the image that restricts a patch-based optimization to the marked outside region for one part of the hole while another part is filled without that restriction. The fill takes no mark.
- **US 10249029 B2, Apple** (filed 2013-07-30, to about 2034-09-27). Claims 1, 7 and 13 need target and source regions divided into blocks, a target block picked because more of its neighbouring blocks hold pixels than other target blocks' do, a search descriptor made of computed visual characteristics (geometric and color), and a source block found through that descriptor by the likeness of the blocks AROUND it. The fill computes no descriptor: every candidate is compared pixel by pixel. The single-scale fill orders its patches as Criminisi 2003 published (known share times edge strength), and the finer levels run over the hole in fixed passes.
- **US 7881913 B2, Harris** (filed 2008-01-30, to about 2029-08-25). Every independent claim is about voids in geospatial model data and choosing between a differential-equation fill and an exemplar fill by a measured property of the void or its source. There is one method here and no such choice.
- **US 8041140 B1, Adobe** (earliest filing 2003-12-30, ran to about 2024-01-02). Every independent claim synthesizes the rate of change between pixels and integrates it. Expired, and the fill copies colors.

## The design, and what it leaves out

Copy fill from coarse to fine. The smallest version of the picture is filled by the single-scale exemplar fill. At each size, one cell per lattice block takes the best source of a full scan of the whole window (for long thin holes, of a square around that cell), other cells take the best of the places that continue their neighbours' sources, and repeat passes redo cells with their neighbourhood in place. A finer size compares patches with the coarser result's colors. The healing membrane of the expired US 6587592 evens the tone at the rim.

What the claims above need and the design does not have:

1. No source place is perturbed, jittered or drawn at random. A place is either the result of a full scan or the unchanged continuation of a neighbour's place.
2. No place, offset, index or candidate list passes between resolutions: the coarse level is dropped after its colors are doubled.
3. One place per cell. No heap, no k best, no grid labels, no compatibility groups.
4. No averaging or weighted mixing of candidates, no patch rotation, scale, mirror or color transform, no gradient-domain step.
5. No user-painted sampling region or mark, line constraint, trained model or other image.
6. No search descriptor: the scans compare candidates by their pixels, never by computed features standing in for them. The row and column means of `avoid_strays` (below) are read only after the scan, against the pixels a candidate would add, not to find a source by its surroundings.

The smallest level's fill may choose, among the near-best candidates of one target's own full scan, the one that best carries on the known rows or columns (`avoid_strays`). That set is recomputed for each target and dropped after the copy, like the variation pick.

Variation N keeps the check of 2026-09-24: its draw happens only in the single-scale fill of the smallest level, which reuses no neighbour's place, and only colors leave that level. Shifting the anchor lattice moves which cells are searched in full, not any source place.

## Watch list

- 2029-04-27 US 8811749, 2031-04-09 US 8285055, 2031-10-19 US 8571328 and US 8861869: after these, random places next to neighbours' may be looked at again.
- 2034-09-27 US 10249029: a source search through a computed descriptor.
- 2034-10-15 US 9396530: coordinates carried between resolutions.
- Any patent granted from the 2004 video completion work: averaging of overlapping patches.

Sources: [US 8285055B1](https://patents.google.com/patent/US8285055B1/en), [US 8811749B1](https://patents.google.com/patent/US8811749B1/en), [US 8571328B2](https://patents.google.com/patent/US8571328B2/en), [US 8861869B2](https://patents.google.com/patent/US8861869B2/en), [US 8340463B1](https://patents.google.com/patent/US8340463B1/en), [US 8233739B1](https://patents.google.com/patent/US8233739B1/en), [US 8355592B1](https://patents.google.com/patent/US8355592B1/en), [US 9396530B2](https://patents.google.com/patent/US9396530B2/en), [US 10719913B2](https://patents.google.com/patent/US10719913B2/en), [US 8861868B2](https://patents.google.com/patent/US8861868B2/en), [US 9117290B2](https://patents.google.com/patent/US9117290B2/en), [US 8542908B2](https://patents.google.com/patent/US8542908B2/en), [Harrison 2001](http://wscg.zcu.cz/wscg2001/Papers_2001/R285.pdf).
