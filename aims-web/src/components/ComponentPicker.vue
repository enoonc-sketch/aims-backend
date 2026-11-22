<template>
  <el-select v-model="model" filterable clearable :disabled="!deviceId" :placeholder="t('dev.component')" style="width: 180px">
    <el-option v-for="c in options" :key="c" :value="c" />
  </el-select>
</template>

<script setup lang="ts">
import { ref, watch } from 'vue'
import { useI18n } from 'vue-i18n'
import { useDeviceStore } from '@/stores/devices'
import { measurementsApi } from '@/api/measurements'

/** 组分选择：设备配置的测点 + 实际有数据的组分取并集 */
const model = defineModel<string>({ default: '' })
const props = defineProps<{ deviceId: number | null; autoSelect?: boolean }>()
const { t } = useI18n()
const devices = useDeviceStore()
const options = ref<string[]>([])
watch(() => props.deviceId, async id => {
  options.value = []
  if (!id) return
  await devices.load()
  const cfg = devices.byId(id)?.components.map(c => c.component_name) ?? []
  let data: string[] = []
  try { data = await measurementsApi.components(id) } catch { /* 没权限或没数据 */ }
  options.value = [...new Set([...cfg, ...data])]
  if (props.autoSelect && !model.value && options.value.length) model.value = options.value[0]
}, { immediate: true })
</script>
