/* Remove a free block from the free list. */
static void removeFreeBlock(BlockInfo* freeBlock) {
  BlockInfo *nextFree, *prevFree;
  
  nextFree = freeBlock->next;
  prevFree = freeBlock->prev;

  // If the next block is not null, patch its prev pointer.
  if (nextFree != NULL) {
    nextFree->prev = prevFree;
  }

  // If we're removing the head of the free list, set the head to be
  // the next block, otherwise patch the previous block's next pointer.
  if (freeBlock == FREE_LIST_HEAD) {
    FREE_LIST_HEAD = nextFree;
  } else {
    prevFree->next = nextFree;
  }
}

/* Coalesce 'oldBlock' with any preceeding or following free blocks. */
static void coalesceFreeBlock(BlockInfo* oldBlock) {
  BlockInfo *blockCursor;
  BlockInfo *newBlock;
  BlockInfo *freeBlock;
  // size of old block
  size_t oldSize = SIZE(oldBlock->sizeAndTags);
  // running sum to be size of final coalesced block
  size_t newSize = oldSize;

  // Coalesce with any preceding free block
  blockCursor = oldBlock;
  while ((blockCursor->sizeAndTags & TAG_PRECEDING_USED)==0) { 
    // While the block preceding this one in memory (not the
    // prev. block in the free list) is free:

    // Get the size of the previous block from its boundary tag.
    size_t size = SIZE(*((size_t*)UNSCALED_POINTER_SUB(blockCursor, WORD_SIZE)));
    // Use this size to find the block info for that block.
    freeBlock = (BlockInfo*)UNSCALED_POINTER_SUB(blockCursor, size);
    // Remove that block from free list.
    removeFreeBlock(freeBlock);

    // Count that block's size and update the current block pointer.
    newSize += size;
    blockCursor = freeBlock;
  }
  newBlock = blockCursor;

  // Coalesce with any following free block.
  // Start with the block following this one in memory
  blockCursor = (BlockInfo*)UNSCALED_POINTER_ADD(oldBlock, oldSize);
  while ((blockCursor->sizeAndTags & TAG_USED)==0) {
    // While the block is free:

    size_t size = SIZE(blockCursor->sizeAndTags);
    // Remove it from the free list.
    removeFreeBlock(blockCursor);
    // Count its size and step to the following block.
    newSize += size;
    blockCursor = (BlockInfo*)UNSCALED_POINTER_ADD(blockCursor, size);
  }
  
  // If the block actually grew, remove the old entry from the free
  // list and add the new entry.
  if (newSize != oldSize) {
    // Remove the original block from the free list
    removeFreeBlock(oldBlock);

    // Save the new size in the block info and in the boundary tag
    // and tag it to show the preceding block is used (otherwise, it
    // would have become part of this one!).
    newBlock->sizeAndTags = newSize | TAG_PRECEDING_USED;
    // The boundary tag of the preceding block is the word immediately
    // preceding block in memory where we left off advancing blockCursor.
    *(size_t*)UNSCALED_POINTER_SUB(blockCursor, WORD_SIZE) = newSize | TAG_PRECEDING_USED;  

    // Put the new block in the free list.
    insertFreeBlock(newBlock);
  }
  return;
}

/* Initialize the allocator. */
int mm_init () {
  // Head of the free list.
  BlockInfo *firstFreeBlock;

  // Initial heap size: WORD_SIZE byte heap-header (stores pointer to head
  // of free list), MIN_BLOCK_SIZE bytes of space, WORD_SIZE byte heap-footer.
  size_t initSize = WORD_SIZE+MIN_BLOCK_SIZE+WORD_SIZE;
  size_t totalSize;

  void* mem_sbrk_result = mem_sbrk(initSize);
  //  printf("mem_sbrk returned %p\n", mem_sbrk_result);
  if ((ssize_t)mem_sbrk_result == -1) {
    printf("ERROR: mem_sbrk failed in mm_init, returning %p\n", 
           mem_sbrk_result);
    exit(1);
  }

  firstFreeBlock = (BlockInfo*)UNSCALED_POINTER_ADD(mem_heap_lo(), WORD_SIZE);

  // Total usable size is full size minus heap-header and heap-footer words
  // NOTE: These are different than the "header" and "footer" of a block!
  // The heap-header is a pointer to the first free block in the free list.
  // The heap-footer is used to keep the data structures consistent (see
  // requestMoreSpace() for more info, but you should be able to ignore it).
  totalSize = initSize - WORD_SIZE - WORD_SIZE;

  // The heap starts with one free block, which we initialize now.
  firstFreeBlock->sizeAndTags = totalSize | TAG_PRECEDING_USED;
  firstFreeBlock->next = NULL;
  firstFreeBlock->prev = NULL;
  // boundary tag
  *((size_t*)UNSCALED_POINTER_ADD(firstFreeBlock, totalSize - WORD_SIZE)) = totalSize | TAG_PRECEDING_USED;
  
  // Tag "useless" word at end of heap as used.
  // This is the is the heap-footer.
  *((size_t*)UNSCALED_POINTER_SUB(mem_heap_hi(), WORD_SIZE - 1)) = TAG_USED;

  // set the head of the free list to this new free block.
  FREE_LIST_HEAD = firstFreeBlock;
  return 0;
}

/* Allocate a block of size size and return a pointer to it. */
void* mm_malloc (size_t size) {
  size_t reqSize;
  BlockInfo *ptrFreeBlock = NULL;
  size_t blockSize;
  size_t precedingBlockUseTag;

  // Zero-size requests get NULL.
  if (size == 0) {
    return NULL;
  }

  // Add one word for the initial size header.
  // Note that we don't need a boundary tag when the block is used!
  size += WORD_SIZE;
  if (size <= MIN_BLOCK_SIZE) {
    // Make sure we allocate enough space for a BlockInfo in case we
    // free this block (when we free this block, we'll need to use the
    // next pointer, the prev pointer, and the boundary tag).
    reqSize = MIN_BLOCK_SIZE;
  } else {
    // Round up for correct alignment
    reqSize = ALIGNMENT * ((size + ALIGNMENT - 1) / ALIGNMENT);
  }

  // Find a free block that fits.
  ptrFreeBlock = (BlockInfo *)searchFreeList(reqSize);
  if (ptrFreeBlock == NULL) {
    // No suitable block: grow the heap and try again.
    requestMoreSpace(reqSize);
    ptrFreeBlock = (BlockInfo *)searchFreeList(reqSize);
    if (ptrFreeBlock == NULL) {
      // If this happens, mem_sbrk must have failed and exited,
      // but keep a defensive check.
      return NULL;
    }
  }

  blockSize = SIZE(ptrFreeBlock->sizeAndTags);
  precedingBlockUseTag = ptrFreeBlock->sizeAndTags & TAG_PRECEDING_USED;

  // We will allocate from this free block, so remove it from the free list.
  removeFreeBlock(ptrFreeBlock);

  // Check if we should split the block.
  if (blockSize - reqSize >= MIN_BLOCK_SIZE) {
    // Split: front part becomes allocated, back part remains free.
    BlockInfo *newFreeBlock;
    size_t newFreeSize = blockSize - reqSize;
    size_t *boundaryTag;

    // Set header for allocated block.
    ptrFreeBlock->sizeAndTags = reqSize | precedingBlockUseTag | TAG_USED;

    // Set up the remaining free block just after the allocated one.
    newFreeBlock = (BlockInfo *)UNSCALED_POINTER_ADD(ptrFreeBlock, reqSize);
    newFreeBlock->sizeAndTags = newFreeSize | TAG_PRECEDING_USED; // preceding block is now used

    // Write boundary tag for the new free block.
    boundaryTag = (size_t *)UNSCALED_POINTER_ADD(newFreeBlock, newFreeSize - WORD_SIZE);
    *boundaryTag = newFreeBlock->sizeAndTags;

    // Fix the TAG_PRECEDING_USED bit of the block that follows the new free block
    // (could be the heap footer sentinel).
    {
      BlockInfo *followingBlock = (BlockInfo *)UNSCALED_POINTER_ADD(newFreeBlock, newFreeSize);
      followingBlock->sizeAndTags &= ~TAG_PRECEDING_USED; // preceding is free
    }

    // Insert the new free block into the free list.
    insertFreeBlock(newFreeBlock);
  } else {
    // Don't split; use the entire free block.
    ptrFreeBlock->sizeAndTags = blockSize | precedingBlockUseTag | TAG_USED;

    // Update TAG_PRECEDING_USED for the following block (or the heap footer).
    {
      BlockInfo *followingBlock = (BlockInfo *)UNSCALED_POINTER_ADD(ptrFreeBlock, blockSize);
      followingBlock->sizeAndTags |= TAG_PRECEDING_USED;
    }
  }

  // Return a pointer to the payload (the word after sizeAndTags).
  return (void *)UNSCALED_POINTER_ADD(ptrFreeBlock, WORD_SIZE);
}

/* Free the block referenced by ptr. */
void mm_free (void *ptr) {
  BlockInfo *blockInfo;
  BlockInfo *followingBlock;
  size_t blockSize;
  size_t *boundaryTag;

  if (ptr == NULL) {
    // free(NULL) is a no-op by libc semantics.
    return;
  }

  // Get the BlockInfo header from the user pointer.
  blockInfo = (BlockInfo *)UNSCALED_POINTER_SUB(ptr, WORD_SIZE);

  // Extract the size of the block.
  blockSize = SIZE(blockInfo->sizeAndTags);

  // Mark this block as free: clear TAG_USED, keep TAG_PRECEDING_USED.
  blockInfo->sizeAndTags &= ~TAG_USED;

  // Write the boundary tag at the end of the block to mirror the header
  // (needed for coalescing with a preceding free block).
  boundaryTag = (size_t *)UNSCALED_POINTER_ADD(blockInfo, blockSize - WORD_SIZE);
  *boundaryTag = blockInfo->sizeAndTags;

  // Fix the TAG_PRECEDING_USED bit of the following block
  // (or the heap-footer sentinel word): preceding is now free.
  followingBlock = (BlockInfo *)UNSCALED_POINTER_ADD(blockInfo, blockSize);
  followingBlock->sizeAndTags &= ~TAG_PRECEDING_USED;

  // Insert this block into the free list and coalesce with neighbors.
  insertFreeBlock(blockInfo);
  coalesceFreeBlock(blockInfo);
}