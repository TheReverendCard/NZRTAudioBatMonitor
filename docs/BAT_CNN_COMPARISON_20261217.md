# Local and DOC spectrogram CNNs

17 December 2026 · Offline comparison for the [bat-presence project](BAT_PRESENCE_MODEL_LIFECYCLE.md)

**17 December follow-up.** On the same development recordings, [attention and rotating reviews](#attention-and-review-order) retrieved 912 of 916 long-tail references in 2,601 reviews. [Cross-file context](#faint-calls-cross-file-context-and-pulse-proposals) raised that to 914. The earlier CNN results below remain the baseline.

**Earlier CNN comparison.** HybridBoth was the candidate for bat-presence review, with HybridLT as the local long-tail comparator. On the five local test nights, both hybrids found all 43 bat clips in their first 44 review slots. On DOC, HybridBoth found the most long-tailed bats at the same review workload and flagged many more short tails. These models score recorded BMPs. The experiment does not measure missed captures, demonstrate real-time WAV performance or authorise deployment.

## What was compared

All CNNs give one binary score per recording. Local positives have human bat-presence grades without a confirmed species. HybridLT treats those positives as a proxy for long tails and counts DOC short tails as negatives. HybridBoth counts either DOC species as positive. A positive score cannot identify the species.

| Training set | Local | DOC long tail | DOC short tail | DOC non-bat | Unique files |
|---|---:|---:|---:|---:|---:|
| Local CNN | 11,604 | — | — | — | 11,604 |
| HybridLT | 11,604 | 17,655 | 1,282 | 54,870 | 85,411 |
| HybridBoth | 11,604 | 17,655 | 1,282 | 54,870 | 85,411 |

Local training included AR4, XiaoSD and XiaoRT, with 814 positives. Grades 1 and 2 meant non-bat, 4 and 5 meant bat, and 3 was excluded. DOC training used Eglinton (2019/20 and 2024/25), Trounson and Waipoua/Mataraua. Eglinton used named-observer records. Northland required matching observer, class and site metadata across two formats. These can describe a single decision. No unassigned, possible or machine-only labels were added. Treat the reference labels as provisional.

The frozen manifest separated exact media hashes and reserved recording nights. Waima was held out by location and Eglinton by season (2020/21 and 2022/23). The tests below were excluded from training, checkpoint selection and threshold fitting, but had already been examined in earlier experiments. Use them for development comparisons. Adjacent clips can capture the same pass. Fresh nights and a check for near-duplicates are needed before an independent performance claim.

## Local review costs

Tested on 12–16 December 2026, with 43 bat and 1,281 non-bat clips. Each threshold column shows **bat clips found / non-bat alerts**. The last column fixes the review workload across all five nights.

| Model | Standard or original | Sensitive | Bats in first 47 |
|---|---:|---:|---:|
| Previous local logistic | 39 / 8 | — | 39 |
| Local CNN | 42 / 3 | 43 / 5 | 43 |
| HybridLT | 43 / 1 | 43 / 5 | 43 |
| HybridBoth | 41 / 0 | 43 / 3 | 43 |

Standard HybridLT found all 12 AR4, 21 XiaoRT and 10 XiaoSD positives in batches. Scoring each file alone changed its false-alarm count from one to two. The other local threshold decisions stayed the same. Padding can change edge scores. Verify identical decisions for each clip alone and beside clips of different lengths, then recalibrate on validation data before using a new inference mode.

**Control still needed.** The previous local logistic recogniser is the available comparator. The saved score ledger has no matched stock AviaNZ control. Reconcile original pre-review machine annotations by media hash and report coverage and paired results under the [lifecycle protocol](BAT_PRESENCE_MODEL_LIFECYCLE.md). Keep unavailable predictions separate from negative calls.

## DOC review costs

The long-tail comparison includes 916 long-tailed and 15,676 non-bat recordings. The first two columns show **long tails found / non-bat alerts**. The fixed queue excludes the 398 additional short-tailed clips, which are shown separately at the sensitive or original cutoff.

| Model | Standard or original | Sensitive | Long tails in first 2,601 | Short tails flagged out of 398 |
|---|---:|---:|---:|---:|
| Previous local logistic | 548 / 2,053 | — | 548 | 21 |
| Local CNN | 818 / 2,404 | 834 / 2,989 | 781 | 40 |
| HybridLT | 800 / 341 | 838 / 842 | 862 | 48 |
| HybridBoth | 755 / 55 | 865 / 644 | 892 | 318 |

Sensitive HybridBoth found 31 more long-tailed clips and flagged 2,345 fewer non-bats than sensitive Local. Including both bat species, HybridBoth found 1,183 of 1,314 bat clips (90.0% recall) in 1,827 alerts (64.8% precision). All short-tailed test clips came from Eglinton. Precision depends on the mix of recordings.

The local model found more long tails at Waima (330/337 versus 323/337 for sensitive HybridBoth), with 1,377 versus 167 non-bat alerts. At Eglinton the figures were 504/579 versus 542/579, with 1,612 versus 477 non-bat alerts. Grouping consecutive long-tail clips by recorder and night with a five-minute gap gave 499 of 553 groups detected by sensitive Local, 500 by HybridLT and 519 by HybridBoth. These are approximate encounters.

## Follow-up checks on the saved scores

These comparisons were chosen after seeing the results. No weights or thresholds changed.

**One recorder-night contributed 395 of 644 non-bat alerts (61.3%).** Grouping sensitive HybridBoth alerts by area, season, recorder and survey night identifies Eglinton RC01 on 20–21 November 2020. Of 1,113 reference non-bats, 395 were flagged, including 375 after midnight by filename date. The single labelled long tail was detected. The remaining DOC groups together produced 249 alerts among 14,563 non-bats. Keep the whole night in the benchmark. Scores alone cannot tell us whether repeated noise, reference errors or another cause explains the concentration.

**A larger HybridBoth queue beat merging the hybrids at the same workload.** On all 16,990 DOC test recordings, take the union of the two sensitive alert sets, counting each recording once. Then rank all clips by HybridBoth score alone and inspect the same number. There was no tie at the boundary.

| Review rule | Reviews | Long tails | Short tails | Total bat clips | Non-bat alerts |
|---|---:|---:|---:|---:|---:|
| HybridBoth sensitive | 1,827 | 865 | 318 | 1,183 | 644 |
| Either hybrid sensitive | 2,323 | 876 | 319 | 1,195 | 1,128 |
| Top 2,323 by HybridBoth | 2,323 | 880 | 333 | 1,213 | 1,110 |

At that larger workload, HybridBoth alone found 18 more bat clips than the union. The queue length comes from this test set. Select future thresholds or nightly review budgets using separate validation data. All three sensitive CNNs missed the same 33 long-tailed and 78 short-tailed clips. Keep a random sample from below all cutoffs when estimating misses.

## Training and replication

- Preprocess each oriented 64-bin BMP by trimming the time-edge columns, inverting intensity, zeroing the placeholder row and subtracting the temporal median at each frequency, floored at zero. Max-pool over two frequency bins and six time steps. Keep the full time axis. The physical frequency mapping is uncalibrated.
- Four convolutional layers (8, 16, 24 and 24 channels) feed a temporal scoring layer. Pool valid time positions with a smooth maximum. Train from seed 20261217 using PyTorch 2.15.0+cpu, NumPy 2.5.4, batches of 48, gain 0.78–1.22, AdamW at 0.002 and learning-rate multipliers of 0.35 at epochs 7 and 9. Use weighted binary cross-entropy with positive multiplier 8 and local grade weights 1, 0.7, 0.8 and 1 for grades 1, 2, 4 and 5.
- Each of ten epochs used all local training data. Hybrids also used one of five disjoint DOC groups stratified by area, season and label, rotating twice through the groups. Both used the same initial weights and schedule. DOC supplied 25% of loss weight within each class. This was a single experimental setting. The best DOC contribution remains open.
- Choose the highest average precision on 222 local validation clips from 30–31 October, breaking ties by fewer sensitive and then standard false alarms. Hybrid selection began at epoch five, after one complete DOC pass. The saved models therefore saw different amounts of data. The comparison cannot isolate species labelling alone.
- Set standard and sensitive cutoffs to retain at least 27 and all 28 validation positives respectively. There was no XiaoRT coverage in these validation nights. Apply each model's own raw logit cutoff with a greater-than-or-equal comparison. These scores are uncalibrated.

| Model | Epoch | Standard logit | Sensitive logit |
|---|---:|---:|---:|
| Local CNN | 6 | -1.0349984169006348 | -2.0185368061065674 |
| HybridLT | 5 | -1.788779854774475 | -2.9192256927490234 |
| HybridBoth | 7 | 1.7640678882598877 | -1.3744598627090454 |

### Local artifacts

In the project workspace, open `Bat CNN comparison.md` and `DOC pilot/DOC coverage/CNN comparison/README.md`. The latter describes loading, scoring and reproduction. The three state dictionaries, settings, scripts and individual scores remain local. The verifier checked the saved weights, 18,314 distinct test recordings and 63 operating points. The reproduced Local weights matched the original in-memory digest. DOC media were streamed and temporary numeric inputs removed. No deployment, grade edits or retraining scheduler changes were made.

Ordered tensor SHA-256 values for identifying the saved checkpoints follow. The local JSON files also hold serialised file hashes.

| Model | SHA-256 |
|---|---|
| Local | `60dc54246edd8e28ae43495b9d4026a227a0f037734e8cbe880ec5652acbf57f` |
| HybridLT | `a7c35428064aa72ea904876760b729d05ca74c0ebc8d35c5237b94476b494512` |
| HybridBoth | `659380bf2e7b16d3d7d83f8959ebf9ea28d42331cf62e82bcf8c40b41669317b` |

## Attention and review order

The subsequent offline comparison used the same test panels. A matched CNN, a CNN with temporal attention and finer versions of both trained on 85,745 recordings, including 334 additional reviewer-graded DOC long tails. The scores represent bat presence. Species counts below use the original DOC labels.

| Model | Local at 44 | LT at 1,509 | LT at 2,601 | Mixed at 1,827 | Mixed at 2,323 |
|---|---:|---:|---:|---:|---:|
| Earlier HybridBoth | 43 | 865 | 892 | 1,183 | 1,213 |
| Matched CNN | 43 | 865 | 890 | 1,178 | 1,207 |
| Finer CNN | 42 | 830 | 888 | 1,096 | 1,165 |
| CNN with attention | 43 | 886 | 899 | 1,191 | 1,232 |
| Finer CNN with attention | 41 | 829 | 868 | 1,016 | 1,084 |

At 1,509 LT reviews, attention recovered 28 previous misses and lost seven previous detections. A targeted recheck of the 51 earlier misses graded 19 probable, 28 uncertain and four probably non-bat. None was graded clear. These grades remain separate from the test answers. At 1,827 mixed reviews, attention retrieved 304 short tails versus 318 for the earlier model.

Keeping the first 1,509 attention scores in order and then taking one remaining clip per recorder-night each round raised LT retrieval from 899 to 912 of 916 at 2,601 slots. It gained 14 references and displaced one, covering 183 of 183 positive recorder-nights. At 2,323 mixed slots, rotating after 1,827 increased retrieval from 1,232 to 1,250 of 1,314 and covered 195 of 196 positive recorder-nights. This exploratory ordering needs multiple nights. It cannot improve a one-night queue.

## Faint calls, cross-file context and pulse proposals

These comparisons kept the same local and DOC test panels and used a single training seed. Further training adapted the saved attention model on 11,604 local and 6,434 DOC training clips, including the 334 reviewed positives. Matched arms added lower-contrast and partial calls against real training backgrounds, then extra weight on 275 difficult human-graded non-bats. The grades did not identify particular noise sources. Uncertain grades supplied no new training targets.

A second transformer used model scores and time gaps for up to two files on each side within 30 seconds of a file start on the same recorder-night. The 6,020 isolated DOC test clips retained their individual scores. The context trials on the further-training control and the faint-only arm were added after inspecting the initial results. Pulse scoring used a smaller network trained from scratch on the adaptation subset using clip-level labels. The time locations are unverified suggestions.

All cells count retrieved reference recordings. The first-pass lengths for rotation are unchanged.

| Scoring method | Local at 44 | LT at 1,509 | LT at 2,601 | LT at 2,601 rotated | Mixed at 1,827 | Mixed at 2,323 | Mixed at 2,323 rotated |
|---|---:|---:|---:|---:|---:|---:|---:|
| Original attention | 43 | 886 | 899 | 912 | 1,191 | 1,232 | 1,250 |
| Further training only | 43 | 890 | 907 | 912 | 1,234 | 1,282 | 1,283 |
| Faint and partial calls | 42 | 868 | 903 | 909 | 1,173 | 1,229 | 1,246 |
| Faint calls and hard negatives | 42 | 868 | 903 | 910 | 1,169 | 1,231 | 1,244 |
| Original attention with context | 43 | 897 | 904 | 914 | 1,215 | 1,246 | 1,268 |
| Further training with context | 43 | 892 | 907 | 913 | 1,239 | 1,284 | 1,288 |
| Faint calls with context | 42 | 890 | 905 | 913 | 1,213 | 1,263 | 1,275 |
| Faint calls, hard negatives and context | 42 | 890 | 905 | 913 | 1,213 | 1,262 | 1,275 |
| Local pulse candidates | 40 | 463 | 635 | 725 | 558 | 662 | 713 |
| Pulse sequences | 42 | 565 | 690 | 779 | 624 | 686 | 761 |
| Original attention and pulse average | 43 | 796 | 898 | 894 | 994 | 1,155 | 1,096 |
| Augmented context and pulse average | 42 | 807 | 905 | 892 | 1,020 | 1,191 | 1,128 |

The strongest long-tail result at 2,601 reviews was **914 of 916** using original attention with cross-file context and rotation. It covered every positive recorder-night (183 of 183) and all 72 nights with a single LT reference. The reviewer had graded one of the remaining clips probable and one probably non-bat. At 1,509 reviews, context improved the original model from 886 to 897.

For both species, further training with context and rotation yielded **1,288 of 1,314** at 2,323 reviews (906 LT, 382 ST). Further training alone already reached 1,283 with rotation. At 44 local reviews, both leading approaches captured 43 of 43.

The review cutoff matters. At the threshold chosen for 98% LT recall on validation, further training with context retrieved 909 LT with 2,713 non-bat alerts on the development test, versus 908 and 3,365 for original attention. At the 99% target the same comparison favoured original attention with 913 and 5,186 versus 911 and 5,515. These are score thresholds applied without rotation.

The faint-call arm retrieved 98 of 112 simulated mixtures at 30% foreground contrast in a 112-slot queue, versus 79 for matched further training. The mixtures reused 14 held-out clear local calls with eight background draws each. On original DOC clips the faint-call arm fell from the control's 890 LT to 868 at 1,509 reviews. Adding difficult negatives gave the same count. This simulation did not establish a field improvement.

Pulse sequence scoring helped relative to the local pulse head, from 463 to 565 LT at 1,509 reviews. Neither matched the existing classifier, and averaging pulse scores into the classifier hurt retrieval at that workload. Pulse times have no independent manual reference.

The same development panels were examined repeatedly. Counts measure agreement with recording labels, including uncertain cases. Differences of a few recordings need confirmation on fresh, fully graded nights. No operational recogniser or firmware changed.

## Suggested next experiments

1. Blindly recheck a sample of RC01 alerts and unflagged clips across the night, with other nights mixed in. Record uncertainty and keep the test cohort frozen. If a recurring noise pattern is confirmed, find similar human-verified examples in separate training nights.
2. Standardise padding, test clip-by-clip and batch parity, and add validation nights covering XiaoRT. Compare frozen candidates and stock AviaNZ on fresh, completely graded nights. Report misses, alerts per recorder-night and captures per fixed review budget.
3. Stream a separate DOC development sample. Include model disagreements, high-scoring presumed noise, near-threshold clips and a random sample below both cutoffs. Hide scores and machine labels during grading. Preserve sampling probabilities and keep an independent site or season sealed. Unassigned clips need review before supervised use.
4. Compare HybridBoth with different DOC weights and with short tails excluded versus treated as positives or negatives. Match training steps, run multiple seeds and choose settings on validation data. Evaluate the selected candidate once on the sealed sample.
