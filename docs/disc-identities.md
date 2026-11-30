# Observed disc identities

Four user-supplied CHD Probe 0.1 reports were successfully produced. These are observed boot identities, not full disc integrity or runtime compatibility certifications.

| Region | Product | Revision | Boot bytes | Files | Directories |
|---|---|---|---:|---:|---:|
| EUR | 17707D | V1.002 | 935648 | 688 | 106 |
| USA | 17707N | V1.003 | 935648 | 832 | 100 |
| JAP | T17703M | V1.009 | 932896 | 478 | 100 |

Both EUR images have identical IP and boot hashes and identical ISO directory records, but different CHD header hashes and low-density track metadata. All four report track 3 at LBA 45000 and absolute ISO extents (bias zero). File sizes and directory records do not establish equality of all payload bytes.

The canonical fingerprints are in src/editions.hpp. Unknown identities remain inspectable by the diagnostic tool; runtime support must be validated separately. No disc images, boot binaries or game assets are stored in the repository.
