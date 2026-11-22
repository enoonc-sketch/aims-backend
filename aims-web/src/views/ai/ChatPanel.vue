<template>
  <div class="chat">
    <div class="opts">
      <el-switch v-model="useRag" :active-text="t('ai.useRag')" />
      <el-switch v-model="bindDevice" :active-text="t('ai.bindDevice')" :disabled="!sel.deviceId" />
      <el-button link @click="reset">{{ t('ai.newChat') }}</el-button>
    </div>
    <el-scrollbar ref="scroller" class="msgs">
      <div v-if="!msgs.length" class="quick">
        <el-button v-for="q in quick" :key="q" round size="small" @click="send(q)">{{ q }}</el-button>
      </div>
      <div v-for="(m, i) in msgs" :key="i" :class="['msg', m.role]">
        <div class="bubble">{{ m.text }}</div>
        <div v-if="m.sources?.length" class="src">{{ t('ai.refs') }}: {{ m.sources.join('；') }}</div>
      </div>
      <div v-if="busy" class="msg bot"><div class="bubble typing">…</div></div>
    </el-scrollbar>
    <div class="input">
      <el-input v-model="text" type="textarea" :autosize="{ minRows: 1, maxRows: 5 }" :placeholder="t('ai.chatPh')"
        @keydown.enter.exact.prevent="send()" />
      <el-button type="primary" :loading="busy" :disabled="!text.trim()" @click="send()">{{ t('ai.send') }}</el-button>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed, nextTick, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import type { ScrollbarInstance } from 'element-plus'
import { aiApi } from '@/api/ai'
import { useSelectionStore } from '@/stores/aiSelection'

// 消息文本用插值显示，Vue 会自动转义，不需要旧版的 escHtml
const { t, tm } = useI18n()
const sel = useSelectionStore()
const useRag = ref(true)
const bindDevice = ref(true)
const text = ref('')
const busy = ref(false)
const sessionId = ref<number | null>(null)
const msgs = ref<{ role: 'user' | 'bot' | 'err'; text: string; sources?: string[] }[]>([])
const scroller = ref<ScrollbarInstance>()
const quick = computed(() => tm('ai.quick') as string[])
function reset() { msgs.value = []; sessionId.value = null }
async function send(q?: string) {
  const m = (q ?? text.value).trim()
  if (!m || busy.value) return
  text.value = ''
  msgs.value.push({ role: 'user', text: m })
  busy.value = true
  scroll()
  try {
    const r = await aiApi.chat({ message: m, session_id: sessionId.value, use_rag: useRag.value, device_id: bindDevice.value ? sel.deviceId : null })
    sessionId.value = r.session_id
    msgs.value.push({ role: 'bot', text: r.answer || r.reply || '', sources: r.sources })
  } catch (e: any) {
    msgs.value.push({ role: 'err', text: e.message })
  } finally { busy.value = false; scroll() }
}
function scroll() { nextTick(() => scroller.value?.setScrollTop(1e9)) }
</script>

<style scoped>
.chat { display: flex; flex-direction: column; height: calc(100vh - 260px); min-height: 400px; }
.opts { display: flex; gap: 16px; align-items: center; margin-bottom: 8px; }
.msgs { flex: 1; border: 1px solid var(--el-border-color-lighter); border-radius: 6px; padding: 12px; }
.quick { display: flex; flex-wrap: wrap; gap: 8px; }
.msg { display: flex; flex-direction: column; margin: 8px 0; }
.msg.user { align-items: flex-end; }
.bubble { max-width: 75%; padding: 8px 12px; border-radius: 8px; white-space: pre-wrap; line-height: 1.6; background: var(--el-fill-color-light); }
.user .bubble { background: var(--el-color-primary); color: #fff; }
.err .bubble { background: var(--el-color-danger-light-9); color: var(--el-color-danger); }
.src { font-size: 12px; color: var(--el-text-color-secondary); margin-top: 4px; max-width: 75%; }
.typing { letter-spacing: 3px; }
.input { display: flex; gap: 8px; margin-top: 8px; align-items: flex-end; }
</style>
