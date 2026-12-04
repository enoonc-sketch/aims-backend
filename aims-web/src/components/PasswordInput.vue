<template>
  <div>
    <el-input v-model="model" type="password" show-password :autocomplete="autocomplete"
      @keyup="onKey" @keydown="onKey" @keyup.enter="emit('enter')" />
    <div v-if="caps" class="caps" role="status" aria-live="polite">{{ t('login.caps') }}</div>
  </div>
</template>

<script setup lang="ts">
import { ref } from 'vue'
import { useI18n } from 'vue-i18n'
const model = defineModel<string>({ default: '' })
withDefaults(defineProps<{ autocomplete?: string }>(), { autocomplete: 'current-password' })
const emit = defineEmits<{ enter: [] }>()
const { t } = useI18n()
const caps = ref(false)
function onKey(e: KeyboardEvent) { caps.value = !!e.getModifierState?.('CapsLock') }
</script>

<style scoped>
.caps { color: var(--el-color-warning); font-size: 12px; margin-top: 4px; }
</style>
