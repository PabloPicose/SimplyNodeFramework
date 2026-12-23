import { defineConfig } from 'vite'
import react from '@vitejs/plugin-react'

// https://vite.dev/config/
export default defineConfig({
  plugins: [react()],
  // `npm run dev`: the dashboard always connects to its own origin. For an
  // application on another port: SNF_PROFILER_PORT=9000 npm run dev
  server: {
    proxy: { '/ws': { target: `ws://localhost:${process.env.SNF_PROFILER_PORT ?? 8765}`, ws: true } },
  },
  build: {
    // Committed to git and embedded into SNFProfiler by CMake, so building the
    // framework does not need Node. Fixed names keep the diffs in place.
    outDir: '../dashboard',
    emptyOutDir: true,
    rollupOptions: {
      output: {
        entryFileNames: 'assets/[name].js',
        chunkFileNames: 'assets/[name].js',
        assetFileNames: 'assets/[name][extname]',
      },
    },
  },
})
