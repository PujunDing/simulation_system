# Gymir5G GCC model source and local changes

This is the receiver-side Gymir5G / HRCC **GCC model**, not libwebrtc.

- Repository: https://github.com/gehirndienst/gymir5g
- Commit: `80cc2e87ca60885c77d07825f45496558a71a417`
- Original path: `src/model/network/GCCEstimator.h`
- Original URL: https://raw.githubusercontent.com/gehirndienst/gymir5g/80cc2e87ca60885c77d07825f45496558a71a417/src/model/network/GCCEstimator.h
- Preserved original: `GCCEstimator.upstream.h`
- Original SHA-256: `a9e57630dc36f0f104fc0151fe9d8a6218c9658ff394a57ee36d9ab28c0638bf`
- Original obtained from the existing read-only audit snapshot under `reports/gymir_source_audit_20261018`; bytes match its recorded SHA-256.
- License source: https://raw.githubusercontent.com/gehirndienst/gymir5g/80cc2e87ca60885c77d07825f45496558a71a417/LICENSE.md
- License copy: `LICENSE.GPL-3.0.md`
- License SHA-256: `8b1ba204bb69a0ade2bfcf65ef294a920f6bb361b317dba43c7ef29d96332b9b`
- Upstream license: GNU GPL version 3. Retain the upstream notice and license when conveying derived code.
- Upstream header identifies its algorithm source as https://github.com/thegreatwb/HRCC/blob/main/BandwidthEstimator_gcc.py and credits the HRCC paper authors and Nikita Smirnov.

`GCCEstimator.h` is the buildable local derivative. `GCCEstimator.patch` records every source change against the preserved original:

1. Add an explicit `<string>` include, an include guard, and the namespace `holo_baseline::gymir_gcc` so the vendored header can coexist with application headers.
2. Correct the inclusive sequence-range denominator from `maxSequenceNumber - minSequenceNumber` to `double(maxSequenceNumber) - minSequenceNumber + 1.0`. A complete ten-packet sequence otherwise returns a negative loss rate. The existing single-packet "insufficient observation" branch remains unchanged.

No constants, filters, rate-control formulas, thresholds, initial model defaults, or estimation-window behavior were retuned. The adapter separately sets the experiment's requested start rate using the upstream public setter.

This source preservation and change record is an engineering provenance record, not a claim that the upstream model matches any browser's WebRTC implementation.
