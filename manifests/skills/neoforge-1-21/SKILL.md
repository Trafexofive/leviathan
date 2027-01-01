---
name: neoforge-1-21
description: A NeoForge mod for Minecraft 1.21.1, where most remembered code is for another version.
---
- Look up each API with java_api. Java 21, Mojang names.
- DeferredRegister on the bus the @Mod constructor gets; gameplay events on NeoForge.EVENT_BUS. Wrong bus: no error, no call.
- ItemStack has data components, not NBT: DataComponentType with Codec and StreamCodec; get, set, update.
- saveAdditional and loadAdditional take HolderLookup.Provider. setChanged() after a change.
- RegisterCapabilitiesEvent, level.getCapability, BlockCapabilityCache. No LazyOptional.
- CustomPacketPayload with TYPE and STREAM_CODEC, RegisterPayloadHandlersEvent. Never trust the client.
- ResourceLocation.fromNamespaceAndPath. Folders are singular: recipe, loot_table.
- Client classes only in client code. World changes only if !level.isClientSide(). Spread heavy work over ticks.
- Done: runData, runServer and runGameTestServer are clean.
