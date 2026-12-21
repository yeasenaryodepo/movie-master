const releases = 'https://github.com/yeasenaryodepo/movie-master/releases/latest';
const patterns = { mac: /AppleSilicon\.dmg$/i, windows: /DOS-Windows\.zip$/i, checksums: /^SHA256\.txt$/i };

export default {
  async fetch(request) {
    const pattern = patterns[new URL(request.url).searchParams.get('platform')];
    if (!pattern) return new Response('Choose a download.', { status: 400, headers: { 'Cache-Control': 'no-store', 'X-Content-Type-Options': 'nosniff' } });
    let destination = releases;
    try {
      const apiHeaders = {
        Accept: 'application/vnd.github+json',
        'User-Agent': 'Movie-Master-Website',
        ...(process.env.GITHUB_TOKEN ? { Authorization: `Bearer ${process.env.GITHUB_TOKEN}` } : {})
      };
      const result = await fetch('https://api.github.com/repos/yeasenaryodepo/movie-master/releases/latest', {
        headers: apiHeaders,
        signal: AbortSignal.timeout(6000)
      });
      if (result.ok) {
        const release = await result.json();
        const asset = release.assets?.find(item => pattern.test(item.name));
        if (asset?.browser_download_url?.startsWith('https://github.com/yeasenaryodepo/movie-master/releases/download/')) destination = asset.browser_download_url;
      }
    } catch { /* The latest-release page remains available if the API cannot be reached. */ }
    const cache = destination === releases ? 'no-store' : 'public, s-maxage=300, stale-while-revalidate=3600';
    return new Response(null, { status: 307, headers: { Location: destination, 'Cache-Control': cache, 'X-Content-Type-Options': 'nosniff' } });
  }
};
