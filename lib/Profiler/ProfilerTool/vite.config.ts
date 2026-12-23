import { defineConfig } from 'vite'
import react from '@vitejs/plugin-react'
import type { Plugin } from 'vite'

// Puts the script and the styles inside index.html, so that the page also works
// opened from disk, where browsers refuse to load modules.
function singleFile(): Plugin {
  return {
    name: 'single-file',
    enforce: 'post',
    generateBundle(_, bundle) {
      const page = bundle['index.html']
      if (page?.type !== 'asset') return
      let html = String(page.source)
      for (const [name, item] of Object.entries(bundle)) {
        const inline = item.type === 'chunk'
          ? `<script type="module">${item.code.replaceAll('</script', '<\\/script')}</script>`
          : name.endsWith('.css') ? `<style>${item.source}</style>` : null
        if (inline === null) continue
        const tag = new RegExp(`<(script|link)[^>]*"/${name}"[^>]*>(</script>)?`)
        if (!tag.test(html)) this.error(`${name} is not in index.html`)
        html = html.replace(tag, () => inline)
        delete bundle[name]
      }
      page.source = html
    },
  }
}

// https://vite.dev/config/
export default defineConfig({
  plugins: [react(), singleFile()],
  // `npm run dev`: the dashboard always connects to its own origin. For an
  // application on another port: SNF_PROFILER_PORT=9000 npm run dev
  server: {
    proxy: {
      '/ws': { target: `ws://localhost:${process.env.SNF_PROFILER_PORT ?? 8765}`, ws: true },
      '/recordings': `http://localhost:${process.env.SNF_PROFILER_PORT ?? 8765}`,
    },
  },
  build: {
    // Committed to git and embedded into SNFProfiler by CMake, so building the
    // framework does not need Node.
    outDir: '../dashboard',
    emptyOutDir: true,
  },
})
