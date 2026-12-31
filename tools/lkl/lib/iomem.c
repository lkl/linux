#include <string.h>
#include <stdint.h>
#include <lkl_host.h>

#include "iomem.h"

#define IOMEM_OFFSET_BITS		24
#define MAX_IOMEM_REGIONS		256

#define IOMEM_ADDR_TO_INDEX(addr) \
	(((uintptr_t)addr) >> IOMEM_OFFSET_BITS)
#define IOMEM_ADDR_TO_OFFSET(addr) \
	(((uintptr_t)addr) & ((1 << IOMEM_OFFSET_BITS) - 1))
#define IOMEM_INDEX_TO_ADDR(i) \
	(void *)(uintptr_t)(i << IOMEM_OFFSET_BITS)

static struct iomem_region {
	void *data;
	int size;
	const struct lkl_iomem_ops *ops;
} iomem_regions[MAX_IOMEM_REGIONS];

void* register_iomem(void *data, int size, const struct lkl_iomem_ops *ops)
{
	int i;

	if (size > (1 << IOMEM_OFFSET_BITS) - 1)
		return NULL;

	for (i = 1; i < MAX_IOMEM_REGIONS; i++)
		if (!iomem_regions[i].ops)
			break;

	if (i >= MAX_IOMEM_REGIONS)
		return NULL;

	iomem_regions[i].data = data;
	iomem_regions[i].size = size;
	iomem_regions[i].ops = ops;
	return IOMEM_INDEX_TO_ADDR(i);
}

void unregister_iomem(void *base)
{
	uintptr_t index = IOMEM_ADDR_TO_INDEX(base);

	if (index >= MAX_IOMEM_REGIONS) {
		lkl_printf("%s: invalid iomem_addr %p\n", __func__, base);
		return;
	}

	iomem_regions[index].size = 0;
	iomem_regions[index].ops = NULL;
}

static struct iomem_region *iomem_find(uintptr_t addr, int size)
{
	uintptr_t index = IOMEM_ADDR_TO_INDEX(addr);
	int offset = IOMEM_ADDR_TO_OFFSET(addr);
	struct iomem_region *iomem;

	if (index >= MAX_IOMEM_REGIONS)
		return NULL;

	iomem = &iomem_regions[index];
	if (!iomem->ops || size <= 0 || offset >= iomem->size ||
	    size > iomem->size - offset)
		return NULL;

	return iomem;
}

void *lkl_ioremap(lkl_long_t addr, int size)
{
	return iomem_find(addr, size) ? (void *)addr : NULL;
}

int lkl_iomem_access(const volatile void *addr, void *res, int size, int write)
{
	struct iomem_region *iomem = iomem_find((uintptr_t)addr, size);
	int offset = IOMEM_ADDR_TO_OFFSET(addr);
	int ret;

	if (!iomem)
		return -1;

	if (write)
		ret = iomem->ops->write(iomem->data, offset, res, size);
	else
		ret = iomem->ops->read(iomem->data, offset, res, size);

	return ret;
}
