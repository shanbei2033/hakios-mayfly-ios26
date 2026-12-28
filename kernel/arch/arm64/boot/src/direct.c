/* Part of the loader (included by loader.c, not compiled alone): boards whose UEFI has no storage or USB driver. */

#define DIRECT_UFS_MAX_PRDT 128

struct direct_ufs_part {
	efi_block_io io;
	efi_block_media media;
	uint64_t start;
};

static struct direct_ufs_part direct_ufs_parts[BLOCK_MAX_PARTS];
static int direct_ufs_ready;

static inline uint32_t
direct_ufs_rd(uint32_t off)
{
	return *(volatile uint32_t *)(uintptr_t)(PLAT->ufs + off);
}

static inline void
direct_ufs_wr(uint32_t off, uint32_t value)
{
	__asm__ volatile ("dsb sy" ::: "memory");
	*(volatile uint32_t *)(uintptr_t)(PLAT->ufs + off) = value;
	__asm__ volatile ("dsb sy" ::: "memory");
}

static int
direct_smmu_add_stream(uint32_t stream)
{
	volatile uint32_t *smmu;
	uint32_t id1, groups, banks, pages, bank = 0xffffffffu, slot = 0xffffffffu, have = 0;

	if (PLAT->direct.smmu == 0) {
		return 1;
	}
	if (stream > 0x7fff) {
		print("smmu: stream %x is wider than 15 bits\n", (uint64_t)stream);
		return 0;
	}
	smmu = (volatile uint32_t *)(uintptr_t)PLAT->direct.smmu;
	id1 = smmu[0x24 / 4];
	groups = smmu[0x20 / 4] & 0xff;
	banks = id1 & 0xff;
	pages = 1u << (((id1 >> 28) & 7) + 1);
	if (banks == 0) {
		print("smmu: no context banks\n");
		return 0;
	}
	for (uint32_t n = 0; n < groups; n++) {
		uint32_t smr = smmu[(0x800 + 4 * n) / 4];

		if (!(smr & (1u << 31))) {
			if (slot == 0xffffffffu) {
				slot = n;
			}
		} else if ((smr & 0x7fff) == stream) {
			uint32_t s2cr = smmu[(0xc00 + 4 * n) / 4];

			if (stream != 0 || (((s2cr >> 16) & 3) == 0 && (s2cr & 0xff) < banks)) {
				have = 1;
			} else {
				print("smmu: stream 0 is matched but not bypassed\n");
				return 0;
			}
		}
	}
	if (have) {
		return 1;
	}
	if (slot == 0xffffffffu || pages > 128) {
		print("smmu: no free stream match\n");
		return 0;
	}
	for (uint32_t candidate = banks; candidate-- > 0;) {
		volatile uint32_t *cb = (volatile uint32_t *)(uintptr_t)(PLAT->direct.smmu +
		    (uint64_t)(pages + candidate) * 4096);
		uint32_t used = 0;

		if (cb[0] & 1) {
			continue;
		}
		for (uint32_t n = 0; n < groups; n++) {
			uint32_t smr = smmu[(0x800 + 4 * n) / 4];
			uint32_t s2cr = smmu[(0xc00 + 4 * n) / 4];

			if ((smr & (1u << 31)) && (smr & 0x7fff) != stream &&
			    ((s2cr >> 16) & 3) == 0 && (s2cr & 0xff) == candidate) {
				used = 1;
				break;
			}
		}
		if (!used) {
			bank = candidate;
			break;
		}
	}
	if (bank == 0xffffffffu) {
		print("smmu: no free context bank\n");
		return 0;
	}
	{
		volatile uint32_t *cb = (volatile uint32_t *)(uintptr_t)(PLAT->direct.smmu +
		    (uint64_t)(pages + bank) * 4096);

		cb[0] = 0;
		smmu[(0x1800 + 4 * bank) / 4] = 1;
		smmu[(0x1000 + 4 * bank) / 4] = 0x10000;
	}
	smmu[(0xc00 + 4 * slot) / 4] = bank;
	smmu[(0x800 + 4 * slot) / 4] = (1u << 31) | stream;
	__asm__ volatile ("dsb sy" ::: "memory");
	return 1;
}

static int
direct_ufs_command(uint8_t lun, const uint8_t *cdb, unsigned cdb_len, uint64_t data, uint32_t bytes)
{
	volatile uint32_t *utrd = (volatile uint32_t *)(uintptr_t)PLAT->direct.ufs_list;
	volatile uint8_t *ucd = (volatile uint8_t *)(uintptr_t)(PLAT->direct.ufs_list + 0x400);
	volatile uint32_t *prdt = (volatile uint32_t *)(uintptr_t)(PLAT->direct.ufs_list + 0x800);
	static uint8_t tag;
	unsigned n = 0;

	if (PLAT->direct.ufs_list == 0 || cdb == NULL || cdb_len == 0 || cdb_len > 16 ||
	    bytes > DIRECT_UFS_MAX_PRDT * 0x40000u ||
	    (bytes != 0 && (data == 0 || (data & 3) != 0 || data > 0xffffffffffffffffULL - (bytes - 1)))) {
		print("ufs: command %x with %d bytes is not valid\n", cdb == NULL ? 0 : (uint64_t)cdb[0], (uint64_t)bytes);
		return -1;
	}
	for (unsigned i = 0; i < 0x400; i++) {
		ucd[i] = 0;
	}
	for (uint32_t off = 0; off < bytes && n < DIRECT_UFS_MAX_PRDT; n++) {
		uint32_t piece = bytes - off > 0x40000 ? 0x40000 : bytes - off;

		prdt[n * 4] = (uint32_t)(data + off);
		prdt[n * 4 + 1] = (uint32_t)((data + off) >> 32);
		prdt[n * 4 + 2] = 0;
		prdt[n * 4 + 3] = piece - 1;
		off += piece;
	}
	if (bytes != 0 && n == 0) {
		return -1;
	}
	utrd[0] = (1u << 28) | ((bytes ? 2u : 0u) << 25) | (1u << 24);
	utrd[1] = 0;
	utrd[2] = 0x0f;
	utrd[3] = 0;
	utrd[4] = (uint32_t)(PLAT->direct.ufs_list + 0x400);
	utrd[5] = (uint32_t)((PLAT->direct.ufs_list + 0x400) >> 32);
	utrd[6] = (0x80u << 16) | 0x80;
	utrd[7] = (0x100u << 16) | n;
	ucd[0] = 0x01;
	ucd[1] = bytes ? 0x40 : 0;
	ucd[2] = lun;
	ucd[3] = ++tag;
	ucd[12] = (uint8_t)(bytes >> 24);
	ucd[13] = (uint8_t)(bytes >> 16);
	ucd[14] = (uint8_t)(bytes >> 8);
	ucd[15] = (uint8_t)bytes;
	for (unsigned i = 0; i < cdb_len; i++) {
		ucd[16 + i] = cdb[i];
	}
	flush_dcache(PLAT->direct.ufs_list, PLAT->direct.ufs_list + 0x1000);
	if (bytes) {
		flush_dcache(data, data + bytes);
	}
	direct_ufs_wr(0x58, 1);
	for (unsigned waited = 0; (direct_ufs_rd(0x58) & 1) != 0; waited++) {
		if (waited >= 5000000) {
			print("ufs: no answer to command %x\n", (uint64_t)cdb[0]);
			return -1;
		}
		BS->stall(1);
	}
	flush_dcache(PLAT->direct.ufs_list, PLAT->direct.ufs_list + 0x1000);
	if (bytes) {
		flush_dcache(data, data + bytes);
	}
	return (utrd[2] & 0xff) == 0 && ucd[0x200 + 6] == 0 && ucd[0x200 + 7] == 0 ? 0 :
	    (int)(0x1000 | (utrd[2] & 0xff) << 8 | ucd[0x200 + 7]);
}

static int
direct_ufs_read(uint64_t lba, uint32_t blocks, uint64_t data)
{
	uint8_t cdb[10] = { 0x28, 0, (uint8_t)(lba >> 24), (uint8_t)(lba >> 16), (uint8_t)(lba >> 8), (uint8_t)lba, 0,
	    (uint8_t)(blocks >> 8), (uint8_t)blocks, 0 };

	if (blocks == 0 || blocks > DIRECT_UFS_MAX_PRDT * 0x40u || lba > 0xffffffffULL ||
	    lba > 0xffffffffULL - (blocks - 1)) {
		print("ufs: read of %d blocks at %d is not valid\n", (uint64_t)blocks, lba);
		return -1;
	}
	return direct_ufs_command(0, cdb, sizeof(cdb), data, blocks * 4096);
}

static int
direct_ufs_start(void)
{
	static const uint8_t start_unit[6] = { 0x1b, 0, 0, 0, 0x10, 0 };
	static const uint8_t tur[6] = { 0 };
	int r, ok = 0;

	if (direct_ufs_ready) {
		return 1;
	}
	if (PLAT->direct.ufs_list == 0 || PLAT->ufs == 0) {
		print("ufs: direct storage is not described\n");
		return 0;
	}
	if ((direct_ufs_rd(0x34) & 1) == 0 || (direct_ufs_rd(0x30) & 2) == 0 || direct_ufs_rd(0x58) != 0) {
		print("ufs: the controller is not as ABL leaves it (hce %x hcs %x dbr %x)\n",
		    (uint64_t)direct_ufs_rd(0x34), (uint64_t)direct_ufs_rd(0x30), (uint64_t)direct_ufs_rd(0x58));
		return 0;
	}
	if (!direct_smmu_add_stream(PLAT->direct.ufs_stream)) {
		return 0;
	}
	for (unsigned i = 0; i < 0x1000; i++) {
		((volatile uint8_t *)(uintptr_t)PLAT->direct.ufs_list)[i] = 0;
	}
	flush_dcache(PLAT->direct.ufs_list, PLAT->direct.ufs_list + 0x1000);
	direct_ufs_wr(0x60, 0);
	direct_ufs_wr(0x50, (uint32_t)PLAT->direct.ufs_list);
	direct_ufs_wr(0x54, (uint32_t)(PLAT->direct.ufs_list >> 32));
	direct_ufs_wr(0x60, 1);
	r = direct_ufs_command(0xd0, start_unit, sizeof(start_unit), 0, 0);
	for (unsigned i = 0; i < 100; i++) {
		if (direct_ufs_command(0, tur, sizeof(tur), 0, 0) == 0) {
			ok = 1;
			break;
		}
		BS->stall(10000);
	}
	if (!ok) {
		print("ufs: device did not answer TUR after START STOP UNIT (%x)\n", (uint64_t)r);
		return 0;
	}
	print("ufs: controller taken over from ABL, device woken (%x)\n", (uint64_t)r);
	direct_ufs_ready = 1;
	return 1;
}

static efi_status EFIAPI
direct_ufs_part_read(struct efi_block_io *self, uint32_t media_id, uint64_t lba, uint64_t size, void *buf)
{
	struct direct_ufs_part *part = (struct direct_ufs_part *)self;

	(void)media_id;
	if (size == 0) {
		return 0;
	}
	if (buf == NULL || (size & 4095) != 0 || lba > part->media.last_block ||
	    (uint64_t)(uintptr_t)buf > 0xffffffffffffffffULL - (size - 1) ||
	    size / 4096 > part->media.last_block - lba + 1) {
		return EFI_INVALID_PARAMETER;
	}
	for (uint64_t done = 0; done < size;) {
		uint64_t piece = size - done > DIRECT_UFS_MAX_PRDT * 0x40000ULL ?
		    DIRECT_UFS_MAX_PRDT * 0x40000ULL : size - done;
		int r = direct_ufs_read(part->start + lba + done / 4096, (uint32_t)(piece / 4096),
		    (uint64_t)(uintptr_t)buf + done);

		if (r != 0) {
			print("ufs: read of block %d failed: %x\n", part->start + lba + done / 4096, (uint64_t)r);
			return EFI_DEVICE_ERROR;
		}
		done += piece;
	}
	return 0;
}

static efi_status EFIAPI
direct_ufs_part_write(struct efi_block_io *self, uint32_t media_id, uint64_t lba, uint64_t size, void *buf)
{
	(void)self;
	(void)media_id;
	(void)lba;
	(void)size;
	(void)buf;
	return EFI_WRITE_PROTECTED;
}

static efi_status EFIAPI
direct_ufs_part_flush(struct efi_block_io *self)
{
	(void)self;
	return 0;
}

static int
direct_ufs_gpt(uint8_t *gpt, uint32_t *count, uint32_t *entry)
{
	uint8_t header[512];
	uint32_t header_size, header_crc, entries_crc, got;
	uint64_t entries_lba, bytes, blocks;
	int r;

	if (PLAT->direct.ufs_scratch == 0) {
		print("ufs: no scratch memory for the GPT\n");
		return 0;
	}
	if ((r = direct_ufs_read(1, 1, (uint64_t)(uintptr_t)gpt)) != 0 || memcmp(gpt, "EFI PART", 8) != 0) {
		print("ufs: no GPT header on LUN 0 (%x)\n", (uint64_t)r);
		return 0;
	}
	memcpy(header, gpt, sizeof(header));
	header_size = *(uint32_t *)(header + 12);
	header_crc = *(uint32_t *)(header + 16);
	entries_lba = *(uint64_t *)(header + 72);
	*count = *(uint32_t *)(header + 80);
	*entry = *(uint32_t *)(header + 84);
	entries_crc = *(uint32_t *)(header + 88);
	if (header_size < 92 || header_size > sizeof(header)) {
		print("ufs: GPT header size %d: not read\n", (uint64_t)header_size);
		return 0;
	}
	*(uint32_t *)(header + 16) = 0;
	if (ufs_crc32(header, header_size) != header_crc) {
		print("ufs: GPT header CRC failed; refusing its partitions\n");
		return 0;
	}
	if (*entry < 128 || *entry > 4096 || *count == 0 || *count > 128 ||
	    (uint64_t)*count * *entry > 0x100000 || entries_lba == 0 || entries_lba > 0xffffffffULL) {
		print("ufs: GPT entries at %d: %d of %d bytes: not read\n", entries_lba, (uint64_t)*count,
		    (uint64_t)*entry);
		return 0;
	}
	bytes = (uint64_t)*count * *entry;
	blocks = (bytes + 4095) / 4096;
	if (blocks == 0 || blocks > 0xffffffffULL || entries_lba > 0xffffffffULL - (blocks - 1)) {
		print("ufs: GPT entries at %d: %d of %d bytes: not read\n", entries_lba, (uint64_t)*count,
		    (uint64_t)*entry);
		return 0;
	}
	if ((r = direct_ufs_read(entries_lba, (uint32_t)blocks, (uint64_t)(uintptr_t)gpt)) != 0) {
		print("ufs: GPT entries at %d: %d of %d bytes: not read (%x)\n", entries_lba, (uint64_t)*count,
		    (uint64_t)*entry, (uint64_t)r);
		return 0;
	}
	got = ufs_crc32(gpt, bytes);
	if (got != entries_crc) {
		print("ufs: GPT table CRC failed (%x, wanted %x); refusing its partitions\n", (uint64_t)got,
		    (uint64_t)entries_crc);
		return 0;
	}
	return 1;
}

static int
direct_ufs_tables(void)
{
	uint8_t *gpt = (uint8_t *)(uintptr_t)PLAT->direct.ufs_scratch;
	uint32_t count, entry;

	if (!direct_ufs_start()) {
		return 0;
	}
	if (!direct_ufs_gpt(gpt, &count, &entry)) {
		return 0;
	}
	for (uint32_t i = 0; i < count && block_shared.parts + 1 < BLOCK_MAX_PARTS; i++) {
		const uint8_t *e = gpt + i * entry;
		struct loader_block_part *bp = &block_shared.part[block_shared.parts];
		struct direct_ufs_part *part = &direct_ufs_parts[block_shared.parts];
		uint64_t start = *(const uint64_t *)(e + 32), end = *(const uint64_t *)(e + 40);
		unsigned k = 0;

		if (start == 0 || end < start || end > 0xffffffffULL) {
			continue;
		}
		for (; k + 1 < sizeof(bp->name) && k < 36 && e[56 + 2 * k]; k++) {
			bp->name[k] = (char)e[56 + 2 * k];
		}
		bp->name[k] = 0;
		if (memcmp(bp->name, "userdata", 9) == 0) {
			memcpy(bp->name, "darwin", 7);
			print("ufs: userdata (LBA %d..%d) is darwin\n", start, end);
		}
		bp->block_size = 4096;
		bp->blocks = end - start + 1;
		bp->start_lba = start;
		bp->unit = 0;
		bp->lun = 0;
		part->start = start;
		part->media.logical = 1;
		part->media.present = 1;
		part->media.read_only = 1;
		part->media.block_size = 4096;
		part->media.last_block = end - start;
		part->io.media = &part->media;
		part->io.read_blocks = direct_ufs_part_read;
		part->io.write_blocks = direct_ufs_part_write;
		part->io.flush_blocks = direct_ufs_part_flush;
		block_bios[block_shared.parts++] = &part->io;
		block_keep_last();
	}
	return block_shared.parts != 0;
}

static void
direct_ufs_survey(void)
{
	uint8_t *gpt = (uint8_t *)(uintptr_t)PLAT->direct.ufs_scratch;
	uint32_t count, entry;

	if (!direct_ufs_start()) {
		print("ufs: direct storage is not available\n");
		return;
	}
	if (!direct_ufs_gpt(gpt, &count, &entry)) {
		return;
	}
	for (uint32_t i = 0; i < count; i++) {
		const uint8_t *e = gpt + i * entry;
		uint64_t start = *(const uint64_t *)(e + 32), end = *(const uint64_t *)(e + 40);
		char name[40];
		unsigned k = 0;

		if (start == 0 || end < start || end > 0xffffffffULL) {
			continue;
		}
		for (; k + 1 < sizeof(name) && k < 36 && e[56 + 2 * k]; k++) {
			name[k] = (char)e[56 + 2 * k];
		}
		name[k] = 0;
		print("ufs: part %s: lba %d..%d, %d KB\n", name, start, end, (end - start + 1) * 4);
	}
}

static void
direct_ufs_block_start(void)
{
	memset(&block_shared, 0, sizeof(block_shared));
	block_parts_kept = 0;
	block_tables();
	if (!direct_ufs_tables()) {
		print("ufs: the block service is off\n");
		return;
	}
	block_shared.magic = BLOCK_MAGIC;
	block_shared.version = BLOCK_VERSION;
	block_shared.size = sizeof(block_shared);
	block_shared.buffer_size = BLOCK_BUFFER_SIZE;
	block_shared.buffer_pa = (uint64_t)(uintptr_t)block_buffer;
	clean_dcache((uint64_t)(uintptr_t)&block_shared,
	    (uint64_t)(uintptr_t)&block_shared + sizeof(block_shared));
	block_enabled = 1;
	print("ufs: block service: %d partitions, page %x, buffer %x of %d KB\n",
	    (uint64_t)block_shared.parts, (uint64_t)(uintptr_t)&block_shared, block_shared.buffer_pa,
	    (uint64_t)(BLOCK_BUFFER_SIZE >> 10));
}

static void
direct_cpus_fast(void)
{
	for (uint32_t d = 0; d < PLAT->direct.epss_domains && d < 4; d++) {
		volatile uint32_t *epss = (volatile uint32_t *)(uintptr_t)PLAT->direct.epss[d];
		uint32_t before = (epss[0x20 / 4] & 0xff) * 192 / 10, best = 0, best_mhz = 0, prev_mhz = 0;

		if (!(epss[0] & 1)) {
			print("cpu: clock domain %d: enable register %x, table starts %x %x, trying anyway\n",
			    (uint64_t)d, (uint64_t)epss[0], (uint64_t)epss[0x100 / 4], (uint64_t)epss[0x104 / 4]);
		}
		for (uint32_t i = 0; i < 40; i++) {
			uint32_t data = epss[(0x100 + 4 * i) / 4];
			uint32_t mhz = data >> 30 ? (data & 0xff) * 192 / 10 : 300;

			if (mhz == prev_mhz) {
				break;
			}
			prev_mhz = mhz;
			if ((data >> 16 & 7) != 1 && mhz > best_mhz) {
				best = i;
				best_mhz = mhz;
			}
		}
		if (best_mhz <= before) {
			print("cpu: clock domain %d: %d MHz now, the table offers no more (best %d MHz): left alone\n",
			    (uint64_t)d, (uint64_t)before, (uint64_t)best_mhz);
			continue;
		}
		epss[0x320 / 4] = best;
		BS->stall(2000);
		print("cpu: clock domain %d: %d MHz before, entry %d (%d MHz) asked, now %d MHz\n",
		    (uint64_t)d, (uint64_t)before, (uint64_t)best, (uint64_t)best_mhz,
		    (uint64_t)((epss[0x20 / 4] & 0xff) * 192 / 10));
	}
}

#define DIRECT_USB_EVENTS_SIZE 4096u
#define DIRECT_USB_TRB(ep)     (PLAT->direct.usb_mem + 0x1000 + 16 * (ep))
#define DIRECT_USB_EP0BUF      (PLAT->direct.usb_mem + 0x2000)
#define DIRECT_USB_GEVNTADRLO  0xc400
#define DIRECT_USB_GEVNTADRHI  0xc404
#define DIRECT_USB_GEVNTSIZ    0xc408
#define DIRECT_USB_GEVNTCOUNT  0xc40c
#define DIRECT_USB_DCFG        0xc700
#define DIRECT_USB_DCTL        0xc704
#define DIRECT_USB_DEVTEN      0xc708
#define DIRECT_USB_DSTS        0xc70c
#define DIRECT_USB_DALEPENA    0xc720
#define DIRECT_USB_DEPCMD(ep)  (0xc80c + 16 * (ep))
#define DIRECT_USB_CMD_CFG     1
#define DIRECT_USB_CMD_XFERCFG 2
#define DIRECT_USB_CMD_STALL   4
#define DIRECT_USB_CMD_CLRSTALL 5
#define DIRECT_USB_CMD_START   6
#define DIRECT_USB_CMD_END     8
#define DIRECT_USB_CMD_STARTCFG 9
#define DIRECT_USB_TRB_NORMAL  1
#define DIRECT_USB_TRB_SETUP   2
#define DIRECT_USB_TRB_STATUS2 3
#define DIRECT_USB_TRB_STATUS3 4
#define DIRECT_USB_TRB_DATA    5

static usb_device_descriptor_set *direct_usb_set;
static uint32_t direct_usb_event_at, direct_usb_xfer_index[4], direct_usb_asked[4], direct_usb_ep0_wants;
static uint32_t direct_usb_ep0_len, direct_usb_new_address, direct_usb_configure;
static int direct_usb_ep_busy[4], direct_usb_ep0_three, direct_usb_buffers;
static struct {
	uint32_t event;
	usb_device_event_data data;
} direct_usb_queue[16];
static uint32_t direct_usb_queue_in, direct_usb_queue_out;

static inline uint32_t
direct_usb_rd(uint32_t off)
{
	return *(volatile uint32_t *)(uintptr_t)(PLAT->direct.usb + off);
}

static inline void
direct_usb_wr(uint32_t off, uint32_t value)
{
	__asm__ volatile ("dsb sy" ::: "memory");
	*(volatile uint32_t *)(uintptr_t)(PLAT->direct.usb + off) = value;
	__asm__ volatile ("dsb sy" ::: "memory");
}

static void
direct_usb_post(uint32_t event, usb_device_event_data *data)
{
	if (direct_usb_queue_in - direct_usb_queue_out < 16) {
		direct_usb_queue[direct_usb_queue_in % 16].event = event;
		direct_usb_queue[direct_usb_queue_in % 16].data = *data;
		direct_usb_queue_in++;
	}
}

static int
direct_usb_cmd(uint32_t ep, uint32_t cmd, uint32_t p0, uint32_t p1)
{
	direct_usb_wr(DIRECT_USB_DEPCMD(ep) - 0xc, 0);
	direct_usb_wr(DIRECT_USB_DEPCMD(ep) - 0x8, p1);
	direct_usb_wr(DIRECT_USB_DEPCMD(ep) - 0x4, p0);
	direct_usb_wr(DIRECT_USB_DEPCMD(ep), cmd | (1u << 10));
	for (int i = 0; i < 1000000; i++) {
		if (!(direct_usb_rd(DIRECT_USB_DEPCMD(ep)) & (1u << 10))) {
			return (direct_usb_rd(DIRECT_USB_DEPCMD(ep)) >> 12) & 0xf;
		}
	}
	print("usb: endpoint %d command %d does not finish\n", (uint64_t)ep, (uint64_t)cmd);
	return -1;
}

static void
direct_usb_start_xfer(uint32_t ep, uint64_t buffer, uint32_t length, uint32_t kind)
{
	volatile uint32_t *trb = (volatile uint32_t *)(uintptr_t)DIRECT_USB_TRB(ep);

	trb[0] = (uint32_t)buffer;
	trb[1] = (uint32_t)(buffer >> 32);
	trb[2] = length;
	trb[3] = 1u | 2u | kind << 4 | 1u << 11;
	flush_dcache(DIRECT_USB_TRB(ep), DIRECT_USB_TRB(ep) + 16);
	direct_usb_asked[ep] = length;
	direct_usb_ep_busy[ep] = 1;
	direct_usb_cmd(ep, DIRECT_USB_CMD_START, (uint32_t)(DIRECT_USB_TRB(ep) >> 32),
	    (uint32_t)DIRECT_USB_TRB(ep));
	direct_usb_xfer_index[ep] = (direct_usb_rd(DIRECT_USB_DEPCMD(ep)) >> 16) & 0x7f;
}

static void
direct_usb_configure_ep(uint32_t ep, uint32_t type, uint32_t packet, uint32_t events, int modify)
{
	uint32_t p0 = type << 1 | packet << 3 | ((ep & 1) ? (ep >> 1) << 17 : 0) |
	    (modify ? 2u << 30 : 0);

	direct_usb_cmd(ep, DIRECT_USB_CMD_CFG, p0, events | ep << 25);
	if (!modify) {
		direct_usb_cmd(ep, DIRECT_USB_CMD_XFERCFG, 1, 0);
	}
}

static void
direct_usb_setup_next(void)
{
	direct_usb_ep0_wants = 0;
	direct_usb_start_xfer(0, DIRECT_USB_EP0BUF, 8, DIRECT_USB_TRB_SETUP);
}

static void
direct_usb_ep0_stall(void)
{
	direct_usb_cmd(0, DIRECT_USB_CMD_STALL, 0, 0);
	direct_usb_setup_next();
}

static void
direct_usb_setup(void)
{
	uint8_t *setup;
	const uint8_t *reply = NULL;
	uint32_t length = 0, wanted;
	static uint8_t small[2];

	flush_dcache(DIRECT_USB_EP0BUF, DIRECT_USB_EP0BUF + 64);
	setup = (uint8_t *)(uintptr_t)DIRECT_USB_EP0BUF;
	wanted = setup[6] | setup[7] << 8;
	direct_usb_new_address = 0xffffffffu;
	direct_usb_configure = 0;
	if (setup[0] == 0x80 && setup[1] == 6) {
		switch (setup[3]) {
		case 1:
			reply = direct_usb_set->device_descriptor;
			length = 18;
			break;
		case 2:
			reply = direct_usb_set->descriptors[0];
			length = reply[2] | reply[3] << 8;
			break;
		case 3:
			if (setup[2] < direct_usb_set->string_count) {
				reply = direct_usb_set->strings[setup[2]];
				length = reply[0];
			}
			break;
		case 6:
			reply = direct_usb_set->device_qualifier;
			length = 10;
			break;
		case 15:
			reply = direct_usb_set->bos;
			length = reply[2] | reply[3] << 8;
			break;
		}
		if (reply == NULL) {
			direct_usb_ep0_stall();
			return;
		}
	} else if (setup[0] == 0x00 && setup[1] == 5) {
		direct_usb_new_address = setup[2] & 0x7f;
		direct_usb_wr(DIRECT_USB_DCFG, (direct_usb_rd(DIRECT_USB_DCFG) & ~(0x7fu << 3)) |
		    direct_usb_new_address << 3);
	} else if (setup[0] == 0x00 && setup[1] == 9) {
		direct_usb_configure = setup[2] ? 1 : 2;
	} else if ((setup[0] & 0x80) && setup[1] == 0) {
		small[0] = small[1] = 0;
		reply = small;
		length = 2;
	} else if (setup[0] == 0x80 && setup[1] == 8) {
		small[0] = 1;
		reply = small;
		length = 1;
	} else if (setup[0] == 0x02 && setup[1] == 1) {
		uint32_t ep = (setup[4] & 0xf) * 2 + (setup[4] >> 7);

		if (ep < 4 && ep > 1) {
			direct_usb_cmd(ep, DIRECT_USB_CMD_CLRSTALL, 0, 0);
		}
	} else if (setup[0] == 0x01 && setup[1] == 11) {
	} else {
		direct_usb_ep0_stall();
		return;
	}
	if (reply != NULL) {
		if (length > wanted) {
			length = wanted;
		}
		memcpy((void *)(uintptr_t)DIRECT_USB_EP0BUF, reply, length);
		direct_usb_ep0_len = length;
		direct_usb_ep0_three = 1;
		direct_usb_ep0_wants = 1;
	} else {
		direct_usb_ep0_three = 0;
		direct_usb_ep0_wants = 2;
	}
}

static void
direct_usb_configured(void)
{
	usb_device_event_data data;

	if (direct_usb_configure == 1) {
		direct_usb_cmd(0, DIRECT_USB_CMD_STARTCFG | 2u << 16, 0, 0);
		direct_usb_configure_ep(2, 2, 512, 1u << 8, 0);
		direct_usb_configure_ep(3, 2, 512, 1u << 8, 0);
		direct_usb_wr(DIRECT_USB_DALEPENA, direct_usb_rd(DIRECT_USB_DALEPENA) | 0xc);
		memset(&data, 0, sizeof(data));
		data.device_state = UsbDeviceStateConnected;
		direct_usb_post(UsbDeviceEventDeviceStateChange, &data);
	}
	direct_usb_configure = 0;
}

static void
direct_usb_poll(void)
{
	uint32_t count = direct_usb_rd(DIRECT_USB_GEVNTCOUNT) & 0xffff;
	usb_device_event_data data;

	while (count >= 4) {
		volatile uint32_t *word = (volatile uint32_t *)(uintptr_t)(PLAT->direct.usb_mem + direct_usb_event_at);
		uint32_t event;

		flush_dcache((uint64_t)(uintptr_t)word, (uint64_t)(uintptr_t)word + 4);
		event = *word;
		direct_usb_event_at = (direct_usb_event_at + 4) % DIRECT_USB_EVENTS_SIZE;
		direct_usb_wr(DIRECT_USB_GEVNTCOUNT, 4);
		count -= 4;
		if (event & 1) {
			uint32_t kind = event >> 8 & 0xf;

			if (kind == 0 || kind == 1) {
				memset(&data, 0, sizeof(data));
				data.device_state = UsbDeviceStateDisconnected;
				direct_usb_post(UsbDeviceEventDeviceStateChange, &data);
				direct_usb_wr(DIRECT_USB_DCFG, direct_usb_rd(DIRECT_USB_DCFG) & ~(0x7fu << 3));
			} else if (kind == 2) {
				direct_usb_configure_ep(0, 0, 64, 1u << 8 | 1u << 10, 1);
				direct_usb_configure_ep(1, 0, 64, 1u << 8 | 1u << 10, 1);
			}
			continue;
		}
		uint32_t ep = event >> 1 & 0x1f, kind = event >> 6 & 0xf, status = event >> 12 & 0xf;

		if (ep > 3) {
			continue;
		}
		if (kind == 1) {
			direct_usb_ep_busy[ep] = 0;
			if (ep < 2) {
				volatile uint32_t *trb = (volatile uint32_t *)(uintptr_t)DIRECT_USB_TRB(ep);

				flush_dcache(DIRECT_USB_TRB(ep), DIRECT_USB_TRB(ep) + 16);
				if ((trb[3] >> 4 & 0x3f) == DIRECT_USB_TRB_SETUP) {
					direct_usb_setup();
				} else if ((trb[3] >> 4 & 0x3f) == DIRECT_USB_TRB_DATA) {
					direct_usb_ep0_wants = 2;
				} else {
					direct_usb_configured();
					direct_usb_setup_next();
				}
			} else {
				volatile uint32_t *trb = (volatile uint32_t *)(uintptr_t)DIRECT_USB_TRB(ep);

				flush_dcache(DIRECT_USB_TRB(ep), DIRECT_USB_TRB(ep) + 16);
				memset(&data, 0, sizeof(data));
				data.transfer.status = UsbDeviceTransferStatusCompleteOK;
				data.transfer.endpoint_index = ep == 2 ? 0x01 : 0x81;
				data.transfer.bytes_completed = direct_usb_asked[ep] - (trb[2] & 0xffffff);
				direct_usb_post(UsbDeviceEventTransferNotification, &data);
			}
		} else if (kind == 3 && ep < 2) {
			if ((status & 3) == 1 && direct_usb_ep0_wants == 1) {
				direct_usb_ep0_wants = 0;
				clean_dcache(DIRECT_USB_EP0BUF, DIRECT_USB_EP0BUF + 512);
				direct_usb_start_xfer(1, DIRECT_USB_EP0BUF, direct_usb_ep0_len, DIRECT_USB_TRB_DATA);
			} else if ((status & 3) == 2 && direct_usb_ep0_wants == 2) {
				direct_usb_ep0_wants = 0;
				direct_usb_start_xfer(ep, DIRECT_USB_EP0BUF, 0,
				    direct_usb_ep0_three ? DIRECT_USB_TRB_STATUS3 : DIRECT_USB_TRB_STATUS2);
			}
		}
	}
}

static efi_status
direct_usb_start_ex(usb_device_descriptor_set *set)
{
	volatile uint32_t *gcc;

	direct_usb_set = set;
	if (PLAT->direct.usb == 0 || PLAT->direct.usb_mem == 0 || PLAT->direct.usb_xfer == 0) {
		print("usb: direct controller is not described\n");
		return EFI_DEVICE_ERROR;
	}
	if (PLAT->direct.usb_gcc != 0) {
		gcc = (volatile uint32_t *)(uintptr_t)PLAT->direct.usb_gcc;
		if ((gcc[PLAT->direct.usb_gdsc / 4] >> 31) == 0 ||
		    (gcc[PLAT->direct.usb_master / 4] >> 31) != 0) {
			print("usb: the controller has no power or no clock (gdsc %x, master %x)\n",
			    (uint64_t)gcc[PLAT->direct.usb_gdsc / 4],
			    (uint64_t)gcc[PLAT->direct.usb_master / 4]);
			return EFI_DEVICE_ERROR;
		}
	}
	memset(direct_usb_ep_busy, 0, sizeof(direct_usb_ep_busy));
	memset(direct_usb_xfer_index, 0, sizeof(direct_usb_xfer_index));
	memset(direct_usb_asked, 0, sizeof(direct_usb_asked));
	memset(direct_usb_queue, 0, sizeof(direct_usb_queue));
	direct_usb_event_at = 0;
	direct_usb_ep0_wants = 0;
	direct_usb_ep0_len = 0;
	direct_usb_new_address = 0xffffffffu;
	direct_usb_configure = 0;
	direct_usb_ep0_three = 0;
	direct_usb_buffers = 0;
	direct_usb_queue_in = 0;
	direct_usb_queue_out = 0;
	if (!direct_smmu_add_stream(0)) {
		return EFI_DEVICE_ERROR;
	}
	direct_usb_wr(DIRECT_USB_DCTL, direct_usb_rd(DIRECT_USB_DCTL) & ~(1u << 31));
	for (int i = 0; i < 100000 && !(direct_usb_rd(DIRECT_USB_DSTS) & (1u << 22)); i++) {
	}
	for (unsigned i = 0; i < 0x3000; i++) {
		((volatile uint8_t *)(uintptr_t)PLAT->direct.usb_mem)[i] = 0;
	}
	flush_dcache(PLAT->direct.usb_mem, PLAT->direct.usb_mem + 0x3000);
	direct_usb_wr(DIRECT_USB_GEVNTADRLO, (uint32_t)PLAT->direct.usb_mem);
	direct_usb_wr(DIRECT_USB_GEVNTADRHI, (uint32_t)(PLAT->direct.usb_mem >> 32));
	direct_usb_wr(DIRECT_USB_GEVNTSIZ, DIRECT_USB_EVENTS_SIZE | 1u << 31);
	direct_usb_wr(DIRECT_USB_GEVNTCOUNT, direct_usb_rd(DIRECT_USB_GEVNTCOUNT) & 0xffff);
	direct_usb_wr(DIRECT_USB_DCFG, direct_usb_rd(DIRECT_USB_DCFG) & ~0x3ffu);
	direct_usb_wr(DIRECT_USB_DEVTEN, 1u | 2u | 4u);
	direct_usb_wr(0xf8800 + 0x10, direct_usb_rd(0xf8800 + 0x10) | 1u << 20 | 1u << 28);
	direct_usb_wr(0xf8800 + 0x30, direct_usb_rd(0xf8800 + 0x30) | 1u << 24);
	direct_usb_cmd(0, DIRECT_USB_CMD_STARTCFG, 0, 0);
	direct_usb_configure_ep(0, 0, 64, 1u << 8 | 1u << 10, 0);
	direct_usb_configure_ep(1, 0, 64, 1u << 8 | 1u << 10, 0);
	direct_usb_wr(DIRECT_USB_DALEPENA, 3);
	direct_usb_setup_next();
	direct_usb_wr(DIRECT_USB_DCTL, direct_usb_rd(DIRECT_USB_DCTL) | 1u << 31);
	for (int i = 0; i < 100000 && (direct_usb_rd(DIRECT_USB_DSTS) & (1u << 22)); i++) {
	}
	print("usb: our own DWC3 peripheral is on (dsts %x, dcfg %x)\n",
	    (uint64_t)direct_usb_rd(DIRECT_USB_DSTS), (uint64_t)direct_usb_rd(DIRECT_USB_DCFG));
	return 0;
}

static efi_status
direct_usb_send(uint8_t endpoint, uint64_t size, void *buffer)
{
	uint32_t ep = endpoint == 0x01 ? 2 : endpoint == 0x81 ? 3 : 0;

	if (ep == 0 || direct_usb_ep_busy[ep] || size > 0x100000) {
		return EFI_DEVICE_ERROR;
	}
	if (ep == 2) {
		size = (size + 511) & ~511ull;
		flush_dcache((uint64_t)(uintptr_t)buffer, (uint64_t)(uintptr_t)buffer + size);
	} else {
		clean_dcache((uint64_t)(uintptr_t)buffer, (uint64_t)(uintptr_t)buffer + size);
	}
	direct_usb_start_xfer(ep, (uint64_t)(uintptr_t)buffer, (uint32_t)size, DIRECT_USB_TRB_NORMAL);
	return 0;
}

static efi_status EFIAPI
direct_usb_handle_event(uint32_t *event, uint64_t *size, usb_device_event_data *data)
{
	direct_usb_poll();
	*size = 0;
	if (direct_usb_queue_out == direct_usb_queue_in) {
		*event = UsbDeviceEventNoEvent;
		return 0;
	}
	*event = direct_usb_queue[direct_usb_queue_out % 16].event;
	*data = direct_usb_queue[direct_usb_queue_out % 16].data;
	*size = sizeof(*data);
	direct_usb_queue_out++;
	if (*event == UsbDeviceEventTransferNotification && data->transfer.endpoint_index == 0x01) {
		flush_dcache(PLAT->direct.usb_xfer, PLAT->direct.usb_xfer + 0x100000);
	}
	return 0;
}

static efi_status EFIAPI
direct_usb_allocate(uint64_t size, void **buffer)
{
	if (size > 0x100000 || direct_usb_buffers == 2) {
		return EFI_OUT_OF_RESOURCES;
	}
	*buffer = (void *)(uintptr_t)(PLAT->direct.usb_xfer + 0x100000ull * direct_usb_buffers++);
	return 0;
}

static efi_status EFIAPI
direct_usb_free(void *buffer)
{
	(void)buffer;
	return 0;
}

static efi_status
direct_usb_abort(uint8_t endpoint)
{
	uint32_t ep = endpoint == 0x01 ? 2 : endpoint == 0x81 ? 3 : 0;

	if (ep != 0 && direct_usb_ep_busy[ep]) {
		direct_usb_cmd(ep, DIRECT_USB_CMD_END | 1u << 11 | direct_usb_xfer_index[ep] << 16, 0, 0);
		direct_usb_ep_busy[ep] = 0;
	}
	return 0;
}

static efi_status
direct_usb_stop(void)
{
	direct_usb_wr(DIRECT_USB_DCTL, direct_usb_rd(DIRECT_USB_DCTL) & ~(1u << 31));
	return 0;
}

static efi_status EFIAPI
direct_usb_stall(uint8_t endpoint, uint8_t state)
{
	(void)endpoint;
	(void)state;
	return 0;
}

static usb_device_protocol direct_usb_protocol = {
	.revision = 0x10000,
	.send = direct_usb_send,
	.handle_event = direct_usb_handle_event,
	.allocate_transfer_buffer = direct_usb_allocate,
	.free_transfer_buffer = direct_usb_free,
	.stop = direct_usb_stop,
	.abort_xfer = direct_usb_abort,
	.set_endpoint_stall_state = direct_usb_stall,
	.start_ex = direct_usb_start_ex,
};
